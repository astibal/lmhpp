"""Suspend/resume contracts with deterministic worker admission and release."""
import contextlib
import http.client
import sys
import time
import unittest
import http_matrix
from http_matrix import Server


class Suspend(unittest.TestCase):
    def test_racing_completion(self):
        with Server('pool') as server:
            for _ in range(20):
                self.assertEqual(server.request('/race')[:2], (200, b'race'))

    def test_disabled(self):
        with Server('disabled') as server:
            with self.assertRaises((http.client.RemoteDisconnected, ConnectionResetError)):
                server.request('/inline')
            self.assertEqual(server.request('/health')[:2], (200, b'alive'))

    def test_upload_rejected(self):
        with Server() as server:
            with self.assertRaises((http.client.RemoteDisconnected, ConnectionResetError, BrokenPipeError)):
                server.request('/inline', body=b'upload', method='POST')
            self.assertEqual(server.request('/health')[:2], (200, b'alive'))

    def test_inline(self):
        with Server() as server:
            status, body, headers = server.request('/inline')
            self.assertEqual((status, body), (201, b'inline'))
            self.assertEqual(dict(headers).get('X-Deferred'), 'yes')

    def test_exception_counters(self):
        with Server() as server:
            self.assertEqual(server.command('exception-stats'), '0 0 0 0 0 0')
            for i in range(1, 4):
                self.assertEqual(server.request('/throw')[0], 500)
                self.assertEqual(server.request('/complete-throw')[0], 204)
                with self.assertRaises((http.client.RemoteDisconnected, ConnectionResetError)):
                    server.request('/state-fail')
                self.assertEqual(server.command('exception-stats'), f'{i} 0 {i} 0 0 {i}')
            self.assertEqual(server.request('/health')[0], 200)
            self.assertEqual(server.command('exception-stats'), '3 0 3 0 0 3')

    def test_handler_exception(self):
        with Server() as server:
            self.assertEqual(server.request('/throw')[:2], (500, b''))

    def test_completion_then_exception(self):
        with Server() as server:
            self.assertEqual(server.request('/complete-throw')[:2], (204, b''))

    def start_work(self, server):
        conn = http.client.HTTPConnection(server.host, server.port, timeout=3)
        conn.sock = server.connect()
        conn.request('GET', '/work')
        self.assertEqual(server.command('started'), 'started')
        return conn

    def reply(self, conn, status=200):
        response = conn.getresponse()
        self.assertEqual((response.status, response.read()), (status, b'done'))

    def test_disconnect(self):
        with Server() as server:
            self.start_work(server).close()
            self.assertEqual(server.command('release'), 'released')
            deadline = time.monotonic() + 3
            while server.stats()[0] != 1:
                self.assertLess(time.monotonic(), deadline)
                time.sleep(.01)
            self.assertEqual(server.stats()[1], 0)
            self.assertEqual(server.request('/health')[:2], (200, b'alive'))

    def test_shutdown_pending(self):
        with Server() as server, contextlib.closing(self.start_work(server)):
            server.process.stdin.write('quit\n')
            server.process.stdin.flush()
            server.process.wait(timeout=5)
            self.assertEqual(server.process.returncode, 0)

    def test_exception_shutdown_pending(self):
        with Server() as server, contextlib.closing(self.start_work(server)):
            server.process.stdin.write('unwind\n')
            server.process.stdin.flush()
            server.process.wait(timeout=5)
            self.assertEqual(server.process.returncode, 0)

    def test_drained_worker_rejects(self):
        with Server() as server:
            self.assertEqual(server.command('drain'), 'drained')
            self.assertEqual(server.request('/work')[0], 503)
            self.assertEqual(server.stats(), (1, 0))

    def test_keepalive(self):
        with Server() as server, contextlib.closing(self.start_work(server)) as conn:
            original = conn.sock
            server.command('drain')
            self.reply(conn)
            conn.request('GET', '/health')
            response = conn.getresponse()
            self.assertEqual((response.status, response.read()), (200, b'alive'))
            self.assertIs(conn.sock, original)


def mode_test(mode):
    def test(self):
        with Server(mode) as server, contextlib.closing(self.start_work(server)) as conn:
            # The first request cannot finish until explicitly released.
            self.assertEqual(server.request('/health')[:2], (200, b'alive'))
            self.assertEqual(server.request('/work')[0], 503)
            self.assertEqual(server.command('release'), 'released')
            self.reply(conn)
            self.assertEqual(server.stats(), (2, 0))
    return test


for mode in ('plain', 'pool', 'tls'):
    setattr(Suspend, 'test_' + mode, mode_test(mode))

if __name__ == '__main__':
    if sys.argv[1:] == ['--list']:
        print(';'.join(n.removeprefix('test_') for n in unittest.defaultTestLoader.getTestCaseNames(Suspend)))
    else:
        http_matrix.BINARY = sys.argv.pop(1)
        if len(sys.argv) > 1:
            sys.argv[1] = 'Suspend.test_' + sys.argv[1]
        unittest.main(verbosity=2)
