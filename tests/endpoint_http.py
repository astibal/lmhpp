"""Endpoint integration reuses the bounded real-socket fixture client."""
import concurrent.futures
import contextlib
import http.client
import sys
import time
import unittest
import http_matrix
from http_matrix import Server


class Endpoint(unittest.TestCase):
    def test_access_denials(self):
        with Server() as server:
            for credential in (None, '', 'Basic valid', 'Bearer', 'Bearer bad token', 'Bearer invalid'):
                headers = [] if credential is None else [('Authorization', credential)]
                status, body, response_headers = server.request('/protected', headers=headers)
                self.assertEqual((status, body), (401, b''))
                self.assertEqual(dict((k.lower(), v) for k, v in response_headers)['www-authenticate'], 'Bearer')
            self.assertEqual(server.request('/auth-counts')[1], b'1 0')

    def test_access_duplicate(self):
        with Server() as server:
            self.assertEqual(server.request('/protected', headers=[
                ('Authorization', 'Bearer valid'), ('Authorization', 'Bearer valid')])[0], 401)
            self.assertEqual(server.request('/auth-counts')[1], b'0 0')

    def test_access_keepalive(self):
        with Server() as server, contextlib.closing(server.http()) as connection:
            original = connection.sock
            for token, status in [('valid', 200), ('revoked', 401), ('valid', 200)]:
                connection.request('GET', '/protected', headers={'Authorization': 'Bearer ' + token})
                response = connection.getresponse()
                self.assertEqual(response.status, status)
                response.read()
                self.assertIs(connection.sock, original)
            self.assertEqual(server.request('/auth-counts')[1], b'3 2')

    def test_access_concurrent(self):
        with Server('pool') as server, concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            def call(i):
                token = 'valid' if i % 2 else 'invalid'
                return server.request('/protected', headers=[('Authorization', 'Bearer ' + token)])[0]
            self.assertEqual(list(pool.map(call, range(40))), [401, 200] * 20)
            self.assertEqual(server.request('/auth-counts')[1], b'40 20')

    def test_access_allowed(self):
        with Server() as server:
            self.assertEqual(server.request('/protected', headers=[('Authorization', 'bEaReR valid')])[:2],
                             (200, b'allowed'))
            self.assertEqual(server.request('/auth-counts')[1], b'1 1')

    def test_access_exception(self):
        with Server() as server:
            self.assertEqual(server.request('/protected', headers=[('Authorization', 'Bearer throw')])[:2],
                             (500, b''))
            self.assertEqual(server.request('/auth-counts')[1], b'1 0')
            self.assertEqual(server.stats(), (1, 0, 0))

    def test_access_custom_denial(self):
        with Server() as server:
            status, body, headers = server.request('/forbidden')
            self.assertEqual((status, body, dict((k.lower(), v) for k, v in headers)['x-denied']), (403, b'forbidden', 'yes'))
            self.assertEqual(server.request('/auth-counts')[1], b'0 0')

    def test_access_body(self):
        with Server() as server:
            for chunked in (False, True):
                self.assertEqual(server.request('/protected-body', b'abc', 'POST', chunked=chunked)[0], 401)
                self.assertEqual(server.request('/protected-body', b'a\x00b', 'POST',
                    headers=[('Authorization', 'Bearer valid')], chunked=chunked)[:2], (200, b'a\x00b'))
            self.assertEqual(server.request('/auth-counts')[1], b'2 2')

    def test_metadata(self):
        with Server() as server:
            self.assertEqual(server.request('/?q=hello')[0:2], (200, b'hello'))
            self.assertEqual(server.request('/other')[0], 404)
            self.assertEqual(server.stats(), (0, 0, 0))

    def test_method_filter(self):
        with Server() as server:
            self.assertEqual(server.request('/only-get')[:2], (200, b'get'))
            self.assertEqual(server.request('/only-get', method='POST', body=b'')[0], 404)
            self.assertEqual(server.request('/only-get/')[0], 404)

    def test_errors(self):
        with Server() as server:
            for path in ('/throw', '/throw-int', '/missing-hook'):
                self.assertEqual(server.request(path)[:2], (500, b''))
            self.assertEqual(server.request('/hook')[:2], (418, b'handled'))
            self.assertEqual(server.stats(), (4, 0, 0))
            self.assertEqual(server.request()[0], 200)

    def test_failed_error_hook(self):
        with Server() as server:
            with self.assertRaises((ConnectionError, http.client.RemoteDisconnected)):
                server.request('/broken')
            self.assertEqual(server.stats(), (1, 1, 0))
            self.assertEqual(server.request()[0], 200)

    def test_state_allocation_failure(self):
        with Server() as server:
            with self.assertRaises((ConnectionError, http.client.RemoteDisconnected)):
                server.request('/state-fail')
            self.assertEqual(server.stats(), (1, 0, 0))

    def test_incremental_budget(self):
        with Server() as server, server.connect() as sock:
            sock.sendall(b'POST /upload HTTP/1.1\r\nHost: local\r\nContent-Length: 33\r\n\r\n' + b'a' * 16)
            time.sleep(.05)
            sock.sendall(b'b' * 17)
            self.assertTrue(http_matrix.is_closed(sock))
            self.assertEqual(server.stats(), (0, 0, 1))

    def test_abandoned_upload(self):
        with Server() as server:
            for _ in range(10):
                with server.connect() as sock:
                    sock.sendall(b'POST /upload HTTP/1.1\r\nHost: local\r\nContent-Length: 32\r\n\r\nx')
            self.assertEqual(server.request()[0], 200)

    def test_keepalive(self):
        with Server() as server, contextlib.closing(server.http()) as connection:
            original = connection.sock
            for method, path, body in [('GET', '/', None), ('POST', '/upload', b'a' * 32),
                                       ('POST', '/upload', b'b' * 32), ('GET', '/throw', None), ('GET', '/', None)]:
                connection.request(method, path, body=body)
                response = connection.getresponse()
                expected = 500 if path == '/throw' else 200
                self.assertEqual(response.status, expected)
                response.read()
                self.assertIs(connection.sock, original)

    def test_concurrent(self):
        with Server('pool') as server:
            def run(index):
                body = str(index).encode()
                self.assertEqual(server.request('/upload', body, 'POST')[1], body)
                self.assertEqual(server.request('/throw')[0], 500)
            with concurrent.futures.ThreadPoolExecutor(max_workers=8) as executor:
                list(executor.map(run, range(40)))
            self.assertEqual(server.stats(), (40, 0, 0))


for path, limit in [('/', 0), ('/upload', 32)]:
    for size in (0, 1, 31, 32, 33):
        for chunked in (False, True):
            def test(self, path=path, limit=limit, size=size, chunked=chunked):
                with Server() as server:
                    body = bytes(range(size))
                    if size > limit:
                        with self.assertRaises((ConnectionError, http.client.RemoteDisconnected)):
                            server.request(path, body, 'POST', chunked=chunked)
                        self.assertEqual(server.stats(), (0, 0, 1))
                    else:
                        expected = b'ok' if path == '/' else body
                        self.assertEqual(server.request(path, body, 'POST', chunked=chunked)[:2], (200, expected))
            setattr(Endpoint, f'test_body_{limit}_{size}_{chunked}', test)


if __name__ == '__main__':
    if sys.argv[1:] == ['--list']:
        print(';'.join(n.removeprefix('test_') for n in unittest.defaultTestLoader.getTestCaseNames(Endpoint)))
    else:
        http_matrix.BINARY = sys.argv.pop(1)
        if len(sys.argv) > 1:
            sys.argv[1] = 'Endpoint.test_' + sys.argv[1]
        unittest.main(verbosity=2)
