"""Supplied listening descriptor ownership, uploads and QOL guards together."""
import http.client
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from pathlib import Path

with tempfile.TemporaryDirectory() as directory:
    key, cert = [str(Path(directory) / name) for name in ('key.pem', 'cert.pem')]
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
                    '-keyout', key, '-out', cert, '-subj', '/CN=localhost', '-days', '1'],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    for mode in ('plain', 'pool', 'tls', 'denied'):
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0))
            listener.listen()
            port = listener.getsockname()[1]
            server = subprocess.Popen([sys.argv[1], str(listener.fileno()), mode, key, cert],
                                      pass_fds=(listener.fileno(),), stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, text=True)

            def connect():
                sock = socket.create_connection(('127.0.0.1', port), timeout=3)

                if mode == 'tls':
                    sock = ssl._create_unverified_context().wrap_socket(sock, server_hostname='localhost')

                return sock

            def request(path='/', body=b'abcdef', chunked=False):
                with connect() as sock:
                    conn = http.client.HTTPConnection('127.0.0.1', port, timeout=3)
                    conn.sock = sock
                    conn.request('POST', path, body=iter([body[:2], body[2:]]) if chunked else body,
                                 encode_chunked=chunked)
                    response = conn.getresponse()
                    return response.status, response.read()

            try:
                assert server.stdout.readline().strip() == 'ready'

                if mode == 'denied':
                    assert request(body=b'') == (403, b'')
                else:
                    assert request() == (200, b'abcdef')
                    assert request(chunked=True) == (200, b'abcdef')
                    assert request(body=b'') == (200, b'')
                    assert request('/missing', body=b'') == (404, b'')

                    for path, body in [('/abort', b'x'), ('/', b'x' * 17)]:
                        try:
                            request(path, body)
                        except (ConnectionError, http.client.RemoteDisconnected):
                            pass
                        else:
                            raise AssertionError('Expected rejected upload')

                    with connect() as slow:
                        slow.sendall(b'GET / HTTP/1.1\r\nHost:')
                        time.sleep(.65)

                        try:
                            assert slow.recv(1) == b''
                        except ConnectionResetError:
                            pass

                    server.stdin.write('restart\n')
                    server.stdin.flush()
                    assert server.stdout.readline().strip() == 'ready'
                    assert request() == (200, b'abcdef')

                print('PASS http/listener/' + mode)
            finally:
                server.communicate('stop\n', timeout=10)
                assert server.returncode == 0
                assert listener.fileno() >= 0
