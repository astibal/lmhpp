"""Native MHD limits over real sockets, including partial headers and uploads."""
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


@contextlib.contextmanager
def daemon(mode, *args):
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        port = reservation.getsockname()[1]

    process = subprocess.Popen([binary, str(port), mode, *args], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, text=True)

    try:
        assert process.stdout.readline().strip() == "ready", mode
        yield port
    finally:
        process.communicate("stop\n", timeout=10)
        assert process.returncode == 0, mode


def connect(port, source="127.0.0.1"):
    return socket.create_connection(("127.0.0.1", port), timeout=5,
                                    source_address=(source, 0))


def closed(connection, timeout=5):
    connection.settimeout(timeout)

    try:
        return connection.recv(4096) == b""
    except (ConnectionResetError, BrokenPipeError):
        return True


def get(port, path="/", context=None):
    cls = http.client.HTTPSConnection if context else http.client.HTTPConnection
    kwargs = {"context": context} if context else {}
    connection = cls("127.0.0.1", port, timeout=5, **kwargs)
    connection.request("GET", path)
    response = connection.getresponse()
    assert response.status == 200 and response.read() == b"ok"
    return connection


subprocess.run([binary, "0", "invalid"], check=True)
print("PASS security/validation")

for mode in ("defaults", "relaxed", "pool"):
    with daemon(mode) as port:
        baseline = get(port)

        if mode == "pool":
            assert closed(baseline.sock)

        baseline.close()
        connection = get(port, "/timeout")
        assert closed(connection.sock)
        connection.close()

print("PASS security/connection-timeout")

with daemon("idle") as port:
    for payload in (b"GET / HTTP/1.1\r\nHost: localhost\r\nX-Slow: ",
                    b"POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 100\r\n\r\na"):
        with connect(port) as connection:
            connection.sendall(payload)
            assert closed(connection)

    # A slow but active sender survives longer than the configured idle timeout.
    with connect(port) as connection:
        connection.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nX-Slow: ")

        for _ in range(8):
            time.sleep(0.25)
            connection.sendall(b"a")

        connection.sendall(b"\r\n\r\n")
        assert b"200 OK" in connection.recv(4096)

print("PASS security/idle-headers-and-body")

with daemon("per-ip") as port:
    first = get(port)  # Keep-alive connection holds the slot.

    with connect(port) as excess:
        assert closed(excess)

    with connect(port, "127.0.0.2") as other:
        other.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n")
        assert b"200 OK" in other.recv(4096)

    first.close()

print("PASS security/per-ip")

with daemon("global") as port:
    first = get(port)

    with connect(port, "127.0.0.2") as pending:
        pending.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n")
        pending.settimeout(0.3)

        try:
            data = pending.recv(4096)
            assert b"200 OK" not in data
        except socket.timeout:
            pass

        first.close()
        pending.settimeout(5)
        assert b"200 OK" in pending.recv(4096)

print("PASS security/global")

with daemon("relaxed") as port:
    with connect(port) as connection:
        connection.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nX-Large: " + b"a" * 20000 + b"\r\n\r\n")
        reply = connection.recv(4096)
        assert b"431" in reply or b"413" in reply

print("PASS security/memory")

with tempfile.TemporaryDirectory() as directory:
    key, cert = (str(pathlib.Path(directory) / name) for name in ("key.pem", "cert.pem"))
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                    "-keyout", key, "-out", cert, "-days", "1", "-subj", "/CN=localhost"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    with daemon("tls", key, cert) as port:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE  # Ephemeral test certificate only.
        baseline = get(port, context=context)
        assert closed(baseline.sock)
        baseline.close()
        connection = get(port, "/timeout", context)
        assert closed(connection.sock)
        connection.close()

print("PASS security/tls")
