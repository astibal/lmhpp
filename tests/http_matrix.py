"""Named black-box contracts for LMHPP, not a general HTTP conformance suite."""
import concurrent.futures
import contextlib
import http.client
import pathlib
import select
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import unittest

BINARY = None


class Server:
    """Own the fixture process, listening socket and bounded control channel."""
    def __init__(self, mode='plain', ipv6=False):
        self.listener = socket.socket(socket.AF_INET6 if ipv6 else socket.AF_INET)
        self.host = '::1' if ipv6 else '127.0.0.1'
        self.listener.bind((self.host, 0))
        self.listener.listen()
        self.port = self.listener.getsockname()[1]
        self.mode = mode
        self.directory = tempfile.TemporaryDirectory()
        args = []
        self.context = None
        if mode == 'tls':
            args = [str(pathlib.Path(self.directory.name) / p) for p in ('key.pem', 'cert.pem')]
            subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
                            '-keyout', args[0], '-out', args[1], '-subj', '/CN=localhost', '-days', '1'],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.context = ssl._create_unverified_context()  # Ephemeral test certificate only.

        self.process = subprocess.Popen([BINARY, str(self.listener.fileno()), mode, *args],
                                        pass_fds=(self.listener.fileno(),), stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, text=True)
        try:
            if self.read_line() != 'ready':
                raise AssertionError('fixture did not start')
        except BaseException:
            self.close()
            raise

    def read_line(self):
        if not select.select([self.process.stdout], [], [], 10)[0]:
            raise AssertionError('fixture control timed out')

        return self.process.stdout.readline().strip()

    def command(self, value):
        self.process.stdin.write(value + '\n')
        self.process.stdin.flush()
        return self.read_line()

    def stats(self):
        return tuple(map(int, self.command('stats').split()))

    def connect(self, source=None, tls=True):
        kwargs = {'source_address': (source, 0)} if source else {}
        sock = socket.create_connection((self.host, self.port), timeout=3, **kwargs)
        if self.context and tls:
            sock = self.context.wrap_socket(sock, server_hostname='localhost')

        return sock

    def http(self):
        conn = http.client.HTTPConnection(self.host, self.port, timeout=3)
        conn.sock = self.connect()
        return conn

    def request(self, path='/', body=None, method='GET', headers=(), chunked=False):
        with contextlib.closing(self.http()) as conn:
            conn.putrequest(method, path)
            for key, value in headers:
                conn.putheader(key, value)

            if body is not None:
                conn.putheader('Transfer-Encoding' if chunked else 'Content-Length',
                               'chunked' if chunked else str(len(body)))
            conn.endheaders()
            if body is not None:
                if chunked:
                    for part in (body[:2], body[2:]):
                        if part:
                            conn.send(f'{len(part):x}\r\n'.encode() + part + b'\r\n')
                    conn.send(b'0\r\n\r\n')
                else:
                    conn.send(body)

            response = conn.getresponse()
            return response.status, response.read(), response.getheaders()

    def close(self):
        try:
            self.process.communicate('quit\n', timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.communicate()
            raise AssertionError('fixture failed to stop')
        finally:
            self.listener.close()
            self.directory.cleanup()
        if self.process.returncode != 0:
            raise AssertionError(f'fixture exited {self.process.returncode}')

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def wait_for(predicate, seconds=3):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(.01)
    raise AssertionError('condition did not become true')


def is_closed(sock):
    try:
        return sock.recv(1) == b''
    except (ConnectionResetError, BrokenPipeError):
        return True


class Matrix(unittest.TestCase):
    """Generated methods remain individually selectable by CTest or unittest."""


def register(name, function):
    setattr(Matrix, 'test_' + name, function)


# Optional metadata and case-folding semantics, including empty versus missing.
metadata = [
    ('header_absent', '/header', (), b'missing'),
    ('header_empty', '/header', [('Value', '')], b'[]'),
    ('header_case', '/header', [('vALue', 'abc')], b'[abc]'),
    ('header_first', '/header', [('Value', 'first'), ('Value', 'second')], b'[first]'),
    ('cookie_absent', '/cookie', (), b'missing'),
    ('cookie_empty', '/cookie', [('Cookie', 'value=')], b'[]'),
    ('cookie_value', '/cookie', [('Cookie', 'other=x; value=abc')], b'[abc]'),
    ('cookie_case', '/cookie', [('Cookie', 'Value=abc')], b'missing'),
    ('query_absent', '/query', (), b'missing'),
    ('query_flag', '/query?value', (), b'[]'),
    ('query_empty', '/query?value=', (), b'[]'),
    ('query_decoded', '/query?value=a%20b%2Fc', (), b'[a b/c]'),
    ('query_plus', '/query?value=a+b', (), b'[a b]'),
    ('query_first', '/query?value=first&value=second', (), b'[first]'),
    ('query_case', '/query?Value=abc', (), b'missing'),
]
for name, path, headers, expected in metadata:
    def test(self, path=path, headers=headers, expected=expected):
        with Server() as server:
            status, body, _ = server.request(path, headers=headers)
            self.assertEqual((status, body), (200, expected))
    register(name, test)

bearers = [('valid', 'Bearer abc', b'[abc]'), ('case', 'bEaReR abc', b'[abc]'),
           ('spaces', 'Bearer   abc', b'[abc]'), ('padding', 'Bearer a+/==', b'[a+/==]'),
           ('trailing', 'Bearer abc \t', b'[abc]'), ('basic', 'Basic abc', b'missing'),
           ('empty', 'Bearer', b'missing'), ('blank', 'Bearer   ', b'missing'),
           ('tab', 'Bearer\tabc', b'missing'), ('internal_space', 'Bearer a b', b'missing'),
           ('padding_only', 'Bearer ===', b'missing'), ('middle_padding', 'Bearer a=b', b'missing'),
           ('comma', 'Bearer a,b', b'missing'), ('colon', 'Bearer a:b', b'missing')]
for name, value, expected in bearers:
    def test(self, value=value, expected=expected):
        with Server() as server:
            self.assertEqual(server.request('/bearer', headers=[('Authorization', value)])[1], expected)
    register('bearer_' + name, test)


def duplicate_bearer(self):
    with Server() as server:
        self.assertEqual(server.request('/bearer', headers=[('Authorization', 'Bearer a'),
                         ('authorization', 'Bearer b')])[1], b'missing')
register('bearer_duplicate', duplicate_bearer)

# Boundaries across every supported upload method and both transfer encodings.
for method in ('POST', 'PUT', 'PATCH', 'DELETE'):
    for size in (0, 1, 31, 32, 33):
        for chunked in (False, True):
            def test(self, method=method, size=size, chunked=chunked):
                with Server() as server:
                    if size > 32:
                        with self.assertRaises((ConnectionError, http.client.RemoteDisconnected)):
                            server.request(body=b'x' * size, method=method, chunked=chunked)
                        self.assertEqual(server.stats()[2], 1)
                    else:
                        self.assertEqual(server.request(body=b'x' * size, method=method,
                                         chunked=chunked)[:2], (200, b'x' * size))
                        self.assertEqual(server.stats()[:4], (0, 0, 0, 0))
            register(f'body_{method}_{size}_' + ('chunked' if chunked else 'length'), test)

for mode in ('plain', 'pool', 'tls'):
    for scenario in ('partial', 'binary', 'restart', 'abort', 'keepalive', 'get_keepalive', 'disconnect', 'fds'):
        def test(self, mode=mode, scenario=scenario):
            with Server(mode) as server:
                if scenario in ('partial', 'binary'):
                    body = bytes(range(32))
                    path = '/partial' if scenario == 'partial' else '/'
                    self.assertEqual(server.request(path, body, 'POST', chunked=True)[:2], (200, body))
                elif scenario == 'restart':
                    for _ in range(5):
                        self.assertEqual(server.command('restart'), 'ready')
                        self.assertEqual(server.request('/method')[1], b'GET')
                elif scenario == 'abort':
                    with self.assertRaises((ConnectionError, http.client.RemoteDisconnected)):
                        server.request('/abort', b'x', 'POST')
                    wait_for(lambda: server.stats()[6] == 1)
                    self.assertEqual(server.stats()[4:6], (1, 1))
                elif scenario in ('keepalive', 'get_keepalive'):
                    with contextlib.closing(server.http()) as conn:
                        original_socket = conn.sock
                        for _ in range(5):
                            method = 'GET' if scenario == 'get_keepalive' else 'POST'
                            body = None if method == 'GET' else b'x' * 32
                            conn.request(method, '/', body=body)
                            response = conn.getresponse()
                            self.assertEqual((response.status, response.read()), (200, body or b''))
                            self.assertIs(conn.sock, original_socket)
                    wait_for(lambda: server.stats()[5] == 5)
                    self.assertEqual(server.stats()[4:6], (5, 5))
                elif scenario == 'disconnect':
                    with server.connect() as sock:
                        sock.sendall(b'POST / HTTP/1.1\r\nHost: local\r\nContent-Length: 30\r\n\r\nx')
                        wait_for(lambda: server.stats()[4] == 1)
                    wait_for(lambda: server.stats()[5] == 1)
                    self.assertEqual(server.stats()[6], 1)
                elif scenario == 'fds':
                    server.request()
                    wait_for(lambda: server.stats()[4] == server.stats()[5])
                    baseline = int(server.command('fds'))
                    for _ in range(15):
                        server.request()
                        server.command('restart')
                    # No clients remain; at most a transient asynchronous close.
                    wait_for(lambda: int(server.command('fds')) <= baseline)
        register(f'{mode}_{scenario}', test)

for method in ('GET', 'HEAD', 'OPTIONS', 'TRACE'):
    def test(self, method=method):
        with Server() as server:
            status, body, _ = server.request('/method', method=method)
            self.assertEqual(status, 200)
            self.assertEqual(body, b'' if method == 'HEAD' else method.encode())
    register('method_' + method, test)

for status in (201, 202, 400, 401, 403, 404, 418, 500, 503):
    def test(self, status=status):
        with Server() as server:
            self.assertEqual(server.request('/?status=' + str(status))[0], status)
    register('response_status_' + str(status), test)

for path, status, body, header in [('/json', 200, b'{"ok":true}', ('Content-Type', 'application/json')),
                                 ('/empty', 204, b'', None), ('/redirect', 303, b'', ('Location', '/next')),
                                 ('/missing', 404, b'', None)]:
    def test(self, path=path, status=status, body=body, header=header):
        with Server() as server:
            result = server.request(path)
            self.assertEqual(result[:2], (status, body))
            if header:
                self.assertIn(header, result[2])
    register('response' + path.replace('/', '_'), test)


def repeated_cookies(self):
    with Server() as server:
        headers = server.request('/cookies')[2]
        self.assertEqual([v for k, v in headers if k.lower() == 'set-cookie'], ['a=1', 'b=2'])
register('response_repeated_cookies', repeated_cookies)

for scenario in ('silent', 'drip', 'completed', 'releases_slot'):
    def test(self, scenario=scenario):
        with Server('deadline') as server:
            if scenario == 'completed':
                with contextlib.closing(server.http()) as conn:
                    original_socket = conn.sock
                    conn.request('GET', '/')
                    conn.getresponse().read()
                    self.assertIs(conn.sock, original_socket)
                    time.sleep(.6)
                    conn.request('GET', '/')
                    response = conn.getresponse()
                    self.assertEqual(response.status, 200)
                    response.read()
                    self.assertIs(conn.sock, original_socket)
                self.assertEqual(server.stats()[0], 0)
            else:
                with server.connect() as sock:
                    started = time.monotonic()
                    if scenario == 'drip':
                        sock.sendall(b'GET / HTTP/1.1\r\nHost: local\r\nX: ')
                        while time.monotonic() - started < .7:
                            try:
                                sock.sendall(b'a')
                            except ConnectionError:
                                break
                            time.sleep(.04)
                    self.assertTrue(is_closed(sock))
                    self.assertLess(time.monotonic() - started, 2)
                self.assertEqual(server.stats()[0], 1)
                if scenario == 'releases_slot':
                    self.assertEqual(server.request()[0], 200)
    register('deadline_' + scenario, test)


def pending_cap(self):
    with Server('cap') as server, server.connect() as first, server.connect() as second:
        with server.connect() as excess:
            self.assertTrue(is_closed(excess))
        self.assertEqual(server.stats()[1], 1)
        first.sendall(b'GET / HTTP/1.1\r\nHost: local\r\n\r\n')
        self.assertIn(b'200 OK', first.recv(4096))
        self.assertEqual(server.request()[0], 200)
        with server.connect(source='127.0.0.2') as other:
            other.sendall(b'GET /ip HTTP/1.1\r\nHost: local\r\n\r\n')
            self.assertIn(b'200 OK', other.recv(4096))
register('pending_cap_release_and_other_ip', pending_cap)


def configuration_snapshot(self):
    with Server() as server:
        self.assertEqual(server.command('snapshot'), 'changed')
        self.assertEqual(server.request(body=b'a', method='POST')[1], b'a')
        self.assertEqual(server.command('restart'), 'ready')
        with self.assertRaises((ConnectionError, http.client.RemoteDisconnected)):
            server.request(body=b'a', method='POST')
register('configuration_snapshot', configuration_snapshot)


def invalid_preserves_daemon(self):
    with Server() as server:
        self.assertEqual(server.command('invalid'), 'retained')
        self.assertEqual(server.request()[0], 200)
register('invalid_preserves_running_daemon', invalid_preserves_daemon)


def stats_reset(self):
    with Server() as server:
        with self.assertRaises((ConnectionError, http.client.RemoteDisconnected)):
            server.request(body=b'x' * 33, method='POST')
        self.assertEqual(server.stats()[2], 1)
        self.assertEqual(server.command('stop'), 'stopped')
        self.assertEqual(server.stats()[:4], (0, 0, 0, 0))
        self.assertEqual(server.command('restart'), 'ready')
        self.assertEqual(server.request()[0], 200)
register('stats_stop_restart', stats_reset)

for mode, size, accepted in [('unguarded', 65536, True), ('zero', 0, True), ('zero', 1, False)]:
    def test(self, mode=mode, size=size, accepted=accepted):
        with Server(mode) as server:
            if accepted:
                self.assertEqual(server.request(body=b'x' * size, method='POST')[1], b'x' * size)
            else:
                with self.assertRaises((ConnectionError, http.client.RemoteDisconnected)):
                    server.request(body=b'x', method='POST')
    register(f'{mode}_body_{size}', test)

for mode, status in [('allow', 200), ('all', 200), ('deny', 403)]:
    def test(self, mode=mode, status=status):
        with Server(mode) as server:
            self.assertEqual(server.request('/ip')[0], status)
    register('ip_policy_' + mode, test)


def ipv6_peer(self):
    with Server(ipv6=True) as server:
        self.assertEqual(server.request('/ip')[1], b'::1')
register('ipv6_peer', ipv6_peer)


def real_peer(self):
    with Server() as server:
        self.assertEqual(server.request('/ip', headers=[('X-Forwarded-For', '192.0.2.1')])[1], b'127.0.0.1')
register('peer_ignores_forwarded_header', real_peer)


def concurrency(self):
    with Server('pool') as server:
        def work(index):
            for _ in range(10):
                body = f'client-{index}'.encode()
                if server.request(body=body, method='POST')[1] != body:
                    raise AssertionError('cross-request body corruption')
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as executor:
            list(executor.map(work, range(8)))
        wait_for(lambda: server.stats()[5] == 80)
        self.assertEqual(server.stats()[4:6], (80, 80))
        self.assertEqual(server.stats()[:4], (0, 0, 0, 0))
register('concurrent_body_isolation', concurrency)


def pipelined(self):
    with Server() as server, server.connect() as sock:
        first = b'POST / HTTP/1.1\r\nHost: local\r\nContent-Length: 32\r\n\r\n' + b'a' * 32
        second = b'POST / HTTP/1.1\r\nHost: local\r\nContent-Length: 32\r\nConnection: close\r\n\r\n' + b'b' * 32
        sock.sendall(first + second)
        data = b''
        while True:
            part = sock.recv(4096)
            if not part:
                break
            data += part
        self.assertEqual(data.count(b'200 OK'), 2)
        self.assertIn(b'a' * 32, data)
        self.assertIn(b'b' * 32, data)
register('pipelined_body_budget_reset', pipelined)

# Native options remain opt-in and use real peer identity.
def native_peer_cap(self):
    with Server('native-ip') as server, contextlib.closing(server.http()) as held:
        held.request('GET', '/')
        held.getresponse().read()
        with server.connect() as excess:
            self.assertTrue(is_closed(excess))
        with server.connect(source='127.0.0.2') as other:
            other.sendall(b'GET /ip HTTP/1.1\r\nHost: local\r\n\r\n')
            self.assertIn(b'200 OK', other.recv(4096))
register('native_peer_cap', native_peer_cap)


def deny_other_peer(self):
    with Server('allow') as server, server.connect(source='127.0.0.2') as other:
        other.sendall(b'GET / HTTP/1.1\r\nHost: local\r\nX-Forwarded-For: 127.0.0.1\r\n\r\n')
        self.assertIn(b'403', other.recv(4096))
register('allowlist_rejects_spoofed_peer', deny_other_peer)


for path in ('/', '/timeout'):
    def test(self, path=path):
        with Server('idle') as server, contextlib.closing(server.http()) as conn:
            conn.request('GET', path)
            response = conn.getresponse()
            self.assertEqual(response.status, 200)
            response.read()
            self.assertTrue(is_closed(conn.sock))
    register('idle_' + ('override' if path == '/timeout' else 'native'), test)


def partial_upload_idle(self):
    with Server('idle') as server, server.connect() as sock:
        sock.sendall(b'POST / HTTP/1.1\r\nHost: local\r\nContent-Length: 30\r\n\r\nx')
        self.assertTrue(is_closed(sock))
        wait_for(lambda: server.stats()[6] == 1)
register('idle_incomplete_upload', partial_upload_idle)


def strict_missing_host(self):
    with Server('strict') as server, server.connect() as sock:
        sock.sendall(b'GET / HTTP/1.1\r\n\r\n')
        self.assertIn(b'400', sock.recv(4096))
register('strict_missing_host', strict_missing_host)


def upgrade_flag(self):
    with Server('upgrade') as server:
        self.assertEqual(server.request('/method')[1], b'GET')
register('upgrade_flag_normal_http', upgrade_flag)


if __name__ == '__main__':
    names = unittest.defaultTestLoader.getTestCaseNames(Matrix)
    if sys.argv[1:] == ['--list']:
        print(';'.join(name.removeprefix('test_') for name in names))
    else:
        BINARY = sys.argv.pop(1)
        if len(sys.argv) > 1:
            sys.argv[1] = 'Matrix.test_' + sys.argv[1]
        unittest.main(verbosity=2)
