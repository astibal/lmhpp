"""Exercise the request wrapper against a real MHD daemon, without mocks."""
import http.client
import socket
import subprocess
import sys

with socket.socket() as reservation:
    reservation.bind(("127.0.0.1", 0))
    port = reservation.getsockname()[1]

server = subprocess.Popen(
    [sys.argv[1], "--serve", str(port)],
    stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
)


def request(path="/", headers=()):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    connection.putrequest("GET", path)

    for name, value in headers:
        connection.putheader(name, value)

    connection.endheaders()
    response = connection.getresponse()
    assert response.status == 202
    assert response.getheader("Content-Type") == "text/plain; charset=utf-8"
    result = response.read().decode().split("\n")
    connection.close()
    return result


try:
    assert server.stdout.readline().strip() == "ready"
    assert request() == ["missing"] * 5 + ["0", "0", "missing"]
    values = request("/?q=hello%20world&flag", [
        ("X-VALUE", "yes"), ("Cookie", "session=abc; Session=def"),
    ])
    assert values == ["[yes]", "[abc]", "[def]", "[hello world]", "[]", "1", "1", "missing"]
    assert request("/?flag=&q=first&q=second")[3:6] == ["[first]", "[]", "1"]
    assert request("/?Q=upper")[3] == "missing"
    assert request(headers=[("Cookie", "session=")])[1] == "[]"
    assert request(headers=[("X-Value", "")])[0] == "[]"
    print("PASS http/metadata")

    for value, expected in [
        ("Bearer abc", "[abc]"), ("bEaReR   Ab9-._~+/==", "[Ab9-._~+/==]"),
        ("Bearer abc \t", "[abc]"), ("Basic abc", "missing"),
        ("Bearer", "missing"), ("Bearer   ", "missing"),
        ("Bearer\tabc", "missing"), ("Bearer a b", "missing"),
        ("Bearer ===", "missing"), ("Bearer a=b", "missing"),
        ("Bearer a,b", "missing"), ("Bearer a:b", "missing"),
    ]:
        assert request(headers=[("Authorization", value)])[-1] == expected, value

    assert request(headers=[("Authorization", "Bearer a"), ("Authorization", "Bearer b")])[-1] == "missing"
    print("PASS http/bearer")
finally:
    server.communicate("stop\n", timeout=10)
    assert server.returncode == 0
