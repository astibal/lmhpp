"""Compile targets are tested as delivered; no source or environment patching."""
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

binary, recipe = sys.argv[1:3]
with tempfile.TemporaryDirectory() as directory, socket.socket() as listener:
    # Match the recipes' wildcard bind when reserving a port. A loopback-only
    # reservation does not exclude collisions on another local address.
    listener.bind(('0.0.0.0', 0))
    port = listener.getsockname()[1]
    args = [str(port)]
    pass_fds = ()
    context = None
    if recipe == '13_listener':
        listener.listen()
        args = [str(listener.fileno())]
        pass_fds = (listener.fileno(),)
    else:
        listener.close()

    if recipe == '12_tls':
        key, cert = [str(pathlib.Path(directory) / p) for p in ('key.pem', 'cert.pem')]
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
                        '-keyout', key, '-out', cert, '-subj', '/CN=localhost', '-days', '1'],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        args += [key, cert]
        context = ssl._create_unverified_context()

    process = subprocess.Popen([binary, *args], pass_fds=pass_fds, stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, text=True)

    def request(path='/', method='GET', body=None, headers=None):
        cls = http.client.HTTPSConnection if context else http.client.HTTPConnection
        kwargs = {'context': context} if context else {}
        with contextlib.closing(cls('127.0.0.1', port, timeout=3, **kwargs)) as conn:
            conn.request(method, path, body=body, headers=headers or {})
            response = conn.getresponse()
            return response.status, response.read(), response.getheaders()

    try:
        if recipe == '18_blocking_start':
            deadline = time.monotonic() + 10
            while True:
                try:
                    assert request()[1] == b'running'
                    break
                except ConnectionRefusedError:
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(.02)
        else:
            assert select.select([process.stdout], [], [], 10)[0], 'startup timeout'
            assert process.stdout.readline().strip() == 'ready'

        expected = {'01_hello': b'Hello!\n', '08_native_limits': b'limited', '09_guards': b'guarded',
                    '12_tls': b'TLS', '13_listener': b'external listener', '14_bind_and_allowlist': b'local',
                    '15_connection_timeout': b'timeout set', '16_lifecycle': b'restarted',
                    '17_legacy_controller': b'legacy callback'}
        if recipe in expected:
            assert request()[:2] == (200, expected[recipe])
        elif recipe == '02_routing':
            assert request('/health')[:2] == (200, b'ok')
            assert request('/health', 'POST')[0] == 405
            assert request('/missing')[0] == 404
        elif recipe == '03_metadata':
            assert request('/?name=Ada', headers={'Cookie': 'session=abc', 'X-Trace': '123'})[1] == b'Ada\nabc\n123'
            assert request()[1] == b'guest\nmissing\nmissing'
        elif recipe == '04_bearer':
            assert request()[0] == 401
            assert request(headers={'Authorization': 'Bearer wrong'})[0] == 401
            assert request(headers={'Authorization': 'Bearer example'})[0] == 200
        elif recipe == '22_suspend_resume':
            assert request('/release', 'POST')[0] == 409
            for shutdown in (False, False, True):
                with contextlib.ExitStack() as stack:
                    clients = [stack.enter_context(contextlib.closing(
                        http.client.HTTPConnection('127.0.0.1', port, timeout=3))) for _ in range(9)]
                    for conn in clients:
                        conn.request('GET', '/work')
                    # Eight requests wait; the ninth confirms the registry reached capacity.
                    readable, _, _ = select.select([c.sock for c in clients], [], [], 3)
                    assert len(readable) == 1, 'expected exactly one rejected request'
                    rejected = next(c for c in clients if c.sock in readable)
                    response = rejected.getresponse()
                    assert response.status == 503
                    response.read()
                    waiting = [c for c in clients if c is not rejected]
                    assert request('/health')[:2] == (200, b'alive\n')
                    assert request('/work', 'POST')[0] == 404
                    if shutdown:
                        process.stdin.write('\n')
                        process.stdin.flush()
                        process.wait(timeout=5)
                        assert process.returncode == 0
                    else:
                        assert request('/release', 'POST')[0] == 204
                        for conn in waiting:
                            response = conn.getresponse()
                            assert (response.status, response.read()) == (200, b'done\n')
                        assert request('/release', 'POST')[0] == 409
        elif recipe == '21_access_check':
            assert request()[0] == 401
            assert request(headers={'Cookie': 'session=expired'})[0] == 401
            assert request(headers={'Cookie': 'session=demo-session'})[:2] == (200, b'session accepted')
        elif recipe == '05_responses':
            assert request('/json')[:2] == (200, b'{"ok":true}')
            assert request('/empty')[:2] == (204, b'')
            assert request('/old')[0] == 303
            assert request('/error')[0] == 503
        elif recipe == '06_headers':
            headers = request()[2]
            assert ('Cache-Control', 'no-store') in headers
            assert len([h for h in headers if h[0].lower() == 'set-cookie']) == 2
        elif recipe == '07_upload':
            assert request(method='POST', body=b'abc')[:2] == (200, b'abc')
            assert request()[0] == 405
        elif recipe == '10_statistics':
            assert request('/stats')[1] == b'0'
            try:
                request('/stats', 'POST', b'x' * 17)
            except (ConnectionError, http.client.RemoteDisconnected):
                pass
            else:
                raise AssertionError('body limit not enforced')
            assert request('/stats')[1] == b'1'
        elif recipe == '20_endpoint_hooks':
            assert request()[:2] == (200, b'ok')
            assert request('/?fail')[:2] == (503, b'temporarily unavailable')
        elif recipe == '19_streaming_controller':
            assert request(method='POST', body=b'x' * 4096)[:2] == (200, b'4096')
            assert request()[0] == 404
        elif recipe == '11_pool':
            assert request()[1] == b'1'
            assert request()[1] == b'2'
        print('PASS example/' + recipe)
    finally:
        try:
            process.communicate('\n', timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.communicate()
            raise AssertionError('example did not terminate')
        assert process.returncode == 0
