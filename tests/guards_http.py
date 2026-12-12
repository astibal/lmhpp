"""Wrapper protections tested with real MHD sockets, including partial consumption."""
import concurrent.futures
import contextlib
import http.client
import pathlib
import socket
import ssl
import subprocess
import sys
import tempfile
import time

binary = sys.argv[1]


class Server:
    def __init__(self, process, port):
        self.process, self.port = process, port

    def command(self, value):
        self.process.stdin.write(value + "\n")
        self.process.stdin.flush()
        return self.process.stdout.readline().strip()

    def stats(self):
        return tuple(map(int, self.command("stats").split()))

    def connect(self, source="127.0.0.1", context=None):
        connection = socket.create_connection(("127.0.0.1", self.port), timeout=3,
                                              source_address=(source, 0))
        return context.wrap_socket(connection, server_hostname="localhost") if context else connection

    def http(self, context=None):
        if context:
            return http.client.HTTPSConnection("127.0.0.1", self.port, timeout=3, context=context)

        return http.client.HTTPConnection("127.0.0.1", self.port, timeout=3)


@contextlib.contextmanager
def daemon(mode="guards", *args):
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]

    process = subprocess.Popen([binary, str(port), mode, *args], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, text=True)
    server = Server(process, port)

    try:
        assert process.stdout.readline().strip() == "ready", mode
        yield server
    finally:
        process.communicate("stop\n", timeout=10)
        assert process.returncode == 0, mode


def wait_for(predicate, timeout=3):
    deadline = time.monotonic() + timeout

    while time.monotonic() < deadline:
        if predicate():
            return

        time.sleep(0.01)

    raise AssertionError("condition timed out")


def closed(connection):
    try:
        data = connection.recv(4096)
        return not data
    except (ConnectionResetError, BrokenPipeError, ssl.SSLError):
        return True


def complete(connection, method="GET", body=None, path="/"):
    connection.request(method, path, body=body)
    response = connection.getresponse()
    result = response.read()
    assert response.status == 200
    return result


def drip(server, context=None):
    with server.connect(context=context) as connection:
        connection.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nX-Slow: ")
        start = time.monotonic()

        while time.monotonic() - start < 1.5:
            try:
                connection.sendall(b"a")
            except OSError:
                break

            time.sleep(0.08)

        assert closed(connection)
        assert time.monotonic() - start < 2.5


# Deliberate process-wide FD exhaustion cannot run inside ASan: its runtime
# itself needs spare descriptors. Keep it as a separate, explicit CTest section.
if len(sys.argv) > 2 and sys.argv[2] == "--exhaustion":
    with daemon("dup-failure") as server:
        with server.connect() as connection:
            assert closed(connection)

        assert server.stats()[3] >= 1

    print("PASS guards/descriptor-exhaustion")
    sys.exit(0)


for mode in ("guards", "pool"):
    with daemon(mode) as server:
        drip(server)
        assert server.stats()[0] == 1

        with server.connect() as silent:
            assert closed(silent)

        assert server.stats()[0] == 2
        assert server.command("invalid") == "retained"
        good = server.http()
        assert complete(good) == b"0"
        time.sleep(0.8)
        assert complete(good) == b"0"  # Deadline is only for the first headers.
        good.close()
        assert server.stats()[0] == 2

print("PASS guards/deadline-and-keepalive")

with daemon("cap-only") as server:
    first, second = server.http(), server.http()
    first.connect()
    second.connect()
    # Use a third connection until the accept callbacks have established the cap.
    with server.connect() as excess:
        assert closed(excess)

    assert server.stats()[1] == 1

    with server.connect("127.0.0.2") as other:
        other.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n")
        assert b"200 OK" in other.recv(4096)

    assert complete(first) == b"0"  # Frees the pending slot, not the TCP connection.
    replacement = server.http()
    assert complete(replacement, "POST", b"x" * 100) == b"100"  # No body cap in this mode.
    replacement.close()
    second.close()  # Frees a pending slot without ever reaching a controller.
    first.close()
    final = server.http()
    assert complete(final) == b"0"
    final.close()

print("PASS guards/pending-per-ip")

with daemon("body-only") as server:
    connection = server.http()

    for body, path in ((b"", "/"), (b"a" * 32, "/"), (b"b" * 32, "/partial"), (b"c" * 32, "/")):
        assert complete(connection, "POST", body, path) == str(len(body)).encode()

    connection.close()

    for chunked in (False, True):
        with server.connect() as upload:
            framing = b"Transfer-Encoding: chunked" if chunked else b"Content-Length: 33"
            upload.sendall(b"POST / HTTP/1.1\r\nHost: localhost\r\n" + framing + b"\r\n\r\n")
            upload.sendall(b"10\r\n" + b"a" * 16 + b"\r\n" if chunked else b"a" * 16)
            time.sleep(0.05)
            upload.sendall(b"11\r\n" + b"b" * 17 + b"\r\n0\r\n\r\n" if chunked else b"b" * 17)
            assert closed(upload)

    assert server.stats()[2] == 2
    connection = server.http()
    connection.request("POST", "/partial", body=iter([b"a" * 16, b"b" * 16]), encode_chunked=True)
    response = connection.getresponse()
    assert response.status == 200 and response.read() == b"32"
    connection.close()

    # Pipelined requests get separate body budgets.
    with server.connect() as pipeline:
        request = b"POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 32\r\n\r\n" + b"x" * 32
        pipeline.sendall(request + request)
        received = b""

        while received.count(b"200 OK") < 2:
            data = pipeline.recv(4096)
            assert data
            received += data

print("PASS guards/body-budget-and-partial-consumption")

with daemon("empty-body") as server:
    connection = server.http()
    assert complete(connection, "POST", b"") == b"0"
    connection.close()

    with server.connect() as upload:
        upload.sendall(b"POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 1\r\n\r\nx")
        assert closed(upload)

    assert server.stats()[2] == 1

with daemon("disabled") as server:
    connection = server.http()
    assert complete(connection, "POST", b"a" * 1024) == b"1024"
    connection.close()
    assert server.stats() == (0, 0, 0, 0)

print("PASS guards/zero-and-disabled")

with daemon("guards") as server:
    pending = server.connect()
    assert server.command("restart") == "ready"
    assert closed(pending)
    pending.close()
    assert server.stats() == (0, 0, 0, 0)
    pending = server.connect()  # Destructor must stop the watchdog and daemon.

pending.close()


print("PASS guards/lifecycle")

with daemon("pool") as server:
    def churn(index):
        source = f"127.0.0.{index + 2}"

        for _ in range(20):
            with server.connect(source) as connection:
                connection.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n")
                assert b"200 OK" in connection.recv(4096)

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as executor:
        list(executor.map(churn, range(8)))

    assert server.stats() == (0, 0, 0, 0)

print("PASS guards/concurrent-churn")

with tempfile.TemporaryDirectory() as directory:
    key, cert = (str(pathlib.Path(directory) / name) for name in ("key.pem", "cert.pem"))
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                    "-keyout", key, "-out", cert, "-days", "1", "-subj", "/CN=localhost"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE

    with daemon("tls", key, cert) as server:
        with server.connect() as no_handshake:
            assert closed(no_handshake)

        drip(server, context)
        assert server.stats()[0] == 2
        connection = server.http(context)
        assert complete(connection, "POST", b"x" * 32) == b"32"
        connection.close()

print("PASS guards/tls")
