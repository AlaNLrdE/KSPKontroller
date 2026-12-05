"""WSL-only fallback that resolves .local mailbox names through Windows (Resolve-DnsName)."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import agent_mailbox
import verify

REAL_CREATE = socket.create_connection


def local_names_fail(address, *args, **kwargs):
    """socket.create_connection where every .local name is unknown, like WSL2 NAT without nss-mdns."""
    if str(address[0]).endswith('.local'):
        raise socket.gaierror(socket.EAI_NONAME, 'Name or service not known')
    if str(address[0]).startswith('192.0.2.'):
        raise ConnectionRefusedError('refused')  # first Windows answer unreachable: try the next one
    return REAL_CREATE(address, *args, **kwargs)


def completed(stdout):
    return subprocess.CompletedProcess(args=[], returncode=0, stdout=stdout, stderr=b'')


class WindowsResolveTest(unittest.TestCase):
    def setUp(self):
        agent_mailbox._wsl_cache.clear()

    def test_success_passes_validated_name_without_shell(self):
        with patch('agent_mailbox.subprocess.run', return_value=completed(b'192.168.100.48\r\n')) as run:
            self.assertEqual(agent_mailbox.windows_ipv4('kspKontrollerPi.local'), ['192.168.100.48'])
        argv, kwargs = run.call_args[0][0], run.call_args[1]
        self.assertEqual(argv[0], agent_mailbox.WSL_POWERSHELL)
        self.assertIn("-Name 'kspKontrollerPi.local' -Type A", argv[-1])
        self.assertNotIn('shell', kwargs)
        self.assertEqual(kwargs['timeout'], agent_mailbox.WSL_RESOLVE_TIMEOUT)

    def test_multiple_addresses_keep_order_and_drop_duplicates(self):
        out = b'192.168.100.48\r\n10.0.0.7\r\n192.168.100.48\r\n\r\n'
        with patch('agent_mailbox.subprocess.run', return_value=completed(out)):
            self.assertEqual(agent_mailbox.windows_ipv4('pi-test.local'), ['192.168.100.48', '10.0.0.7'])

    def test_bad_output_is_a_resolution_failure(self):
        for out in (b'', b'garbage\r\nfe80::1\r\n', b'127.0.0.1\r\n0.0.0.0\r\n224.0.0.251\r\n', b'\xff\xfe'):
            agent_mailbox._wsl_cache.clear()
            with patch('agent_mailbox.subprocess.run', return_value=completed(out)):
                with self.assertRaises(socket.gaierror):
                    agent_mailbox.windows_ipv4('pi-test.local')

    def test_timeout_and_missing_powershell_raise_gaierror(self):
        for error in (subprocess.TimeoutExpired('powershell.exe', 5), FileNotFoundError('powershell.exe')):
            with patch('agent_mailbox.subprocess.run', side_effect=error):
                with self.assertRaises(socket.gaierror):
                    agent_mailbox.windows_ipv4('pi-test.local')

    def test_unsafe_or_non_local_names_never_reach_powershell(self):
        with patch('agent_mailbox.subprocess.run') as run:
            for name in ("pi'; Remove-Item x; '.local", 'pi test.local', 'example.com', '.local', '-x.local',
                         'a' * 64 + '.local', ''):
                with self.assertRaises(socket.gaierror):
                    agent_mailbox.windows_ipv4(name)
        run.assert_not_called()

    def test_cache_is_short_lived(self):
        with patch('agent_mailbox.subprocess.run', return_value=completed(b'192.168.100.48\r\n')) as run, \
                patch('agent_mailbox.time.monotonic', side_effect=[100.0, 130.0, 161.0]):
            for _ in range(3):
                agent_mailbox.windows_ipv4('pi-test.local')
        self.assertEqual(run.call_count, 2)  # 30 s later cached, 61 s later asked again

    def test_wsl_detection_needs_linux_and_powershell(self):
        with patch('agent_mailbox.sys.platform', 'darwin'):
            self.assertFalse(agent_mailbox.on_wsl())
        with patch('agent_mailbox.sys.platform', 'linux'), patch('agent_mailbox.os.path.isfile', return_value=False):
            self.assertFalse(agent_mailbox.on_wsl())
        with patch('agent_mailbox.sys.platform', 'linux'), patch('agent_mailbox.os.path.isfile', return_value=True), \
                patch('agent_mailbox.os.path.exists', return_value=True):
            self.assertTrue(agent_mailbox.on_wsl())

    def test_resolve_with_source(self):
        answer = [(socket.AF_INET, socket.SOCK_STREAM, 6, '', ('192.0.2.10', 0))]
        with patch('agent_mailbox.socket.getaddrinfo', return_value=answer):
            self.assertEqual(agent_mailbox.resolve_ipv4_with_source('pi-test.local'), (['192.0.2.10'], 'getaddrinfo'))
        gai = socket.gaierror(socket.EAI_NONAME, 'unknown')
        with patch('agent_mailbox.socket.getaddrinfo', side_effect=gai), \
                patch('agent_mailbox.on_wsl', return_value=True), \
                patch('agent_mailbox.windows_ipv4', return_value=['192.0.2.20']):
            self.assertEqual(agent_mailbox.resolve_ipv4_with_source('pi-test.local'),
                             (['192.0.2.20'], 'Windows Resolve-DnsName'))
        for wsl, name in ((False, 'pi-test.local'), (True, 'pi-test.lan')):
            with patch('agent_mailbox.socket.getaddrinfo', side_effect=gai), \
                    patch('agent_mailbox.on_wsl', return_value=wsl), patch('agent_mailbox.windows_ipv4') as win:
                with self.assertRaises(socket.gaierror):
                    agent_mailbox.resolve_ipv4_with_source(name)
            win.assert_not_called()


class Echo(BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({'host': self.headers.get('Host'), 'auth': self.headers.get('Authorization')}).encode()
        self.send_response(200)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class TransportTest(unittest.TestCase):
    def setUp(self):
        agent_mailbox._wsl_cache.clear()
        self.server = ThreadingHTTPServer(('127.0.0.1', 0), Echo)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.port = self.server.server_address[1]

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()

    def config(self, host):
        return {'url': 'http://%s:%d' % (host, self.port), 'token': 't'}

    def test_wsl_connects_to_windows_answer_and_keeps_host_header(self):
        with patch('agent_mailbox.on_wsl', return_value=True), patch('socket.create_connection', local_names_fail), \
                patch('agent_mailbox.windows_ipv4', return_value=['192.0.2.1', '127.0.0.1']) as win:
            seen = agent_mailbox.request(self.config('pi-test.local'), '/x')
        self.assertEqual(seen['host'], 'pi-test.local:%d' % self.port)
        self.assertEqual(seen['auth'], 'Bearer t')
        win.assert_called_once_with('pi-test.local')

    def test_each_request_resolves_again(self):
        with patch('agent_mailbox.on_wsl', return_value=True), patch('socket.create_connection', local_names_fail), \
                patch('agent_mailbox.windows_ipv4', return_value=['127.0.0.1']) as win:
            agent_mailbox.request(self.config('pi-test.local'), '/x')
            agent_mailbox.request(self.config('pi-test.local'), '/x')
        self.assertEqual(win.call_count, 2)

    def test_resolvable_names_do_not_ask_windows(self):
        with patch('agent_mailbox.on_wsl', return_value=True), patch('agent_mailbox.windows_ipv4') as win:
            self.assertEqual(agent_mailbox.request(self.config('127.0.0.1'), '/x')['host'],
                             '127.0.0.1:%d' % self.port)
        win.assert_not_called()

    def test_non_local_names_are_untouched_on_wsl(self):
        def fail_all(address, *a, **k):
            raise socket.gaierror(socket.EAI_NONAME, 'Name or service not known')
        with patch('agent_mailbox.on_wsl', return_value=True), patch('socket.create_connection', fail_all), \
                patch('agent_mailbox.windows_ipv4') as win, patch('agent_mailbox.time.sleep'):
            with self.assertRaises(OSError):
                agent_mailbox.request(self.config('pi-test.lan'), '/x')
        win.assert_not_called()

    def test_non_wsl_is_untouched(self):
        with patch('agent_mailbox.on_wsl', return_value=False):
            opener = agent_mailbox.url_opener()
        self.assertFalse(any(isinstance(h, agent_mailbox.WslHTTPHandler) for h in opener.handlers))
        with patch('agent_mailbox.on_wsl', return_value=False), patch('socket.create_connection', local_names_fail), \
                patch('agent_mailbox.windows_ipv4') as win, patch('agent_mailbox.time.sleep'):
            with self.assertRaises(OSError):
                agent_mailbox.request(self.config('pi-test.local'), '/x')
        win.assert_not_called()


class LanNamesViaWindowsTest(unittest.TestCase):
    def test_lan_names_report_the_resolver(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'lan.json'
            path.write_text(json.dumps({'hosts': dict(mac='m.local', pc='p.local', pi='q.local')}))
            ctx = {'args': SimpleNamespace(lan_config=str(path), lan_only=True, lan_timeout=1)}
            verify.results.clear()
            answers = {'m.local': (['192.0.2.1'], 'getaddrinfo'), 'p.local': (['192.0.2.2'], 'getaddrinfo'),
                       'q.local': (['192.0.2.3'], 'Windows Resolve-DnsName')}
            with patch('agent_mailbox.resolve_ipv4_with_source', side_effect=lambda h: answers[h]):
                verify.check_lan_names(ctx)
            text = '\n'.join(str(r) for r in verify.results)
            verify.results.clear()
        self.assertIn('q.local: 192.0.2.3, (via Windows Resolve-DnsName)', text)
        self.assertIn('p.local: 192.0.2.2', text)
        self.assertNotIn('p.local: 192.0.2.2, (via', text)
        self.assertNotIn('FAIL', text)


if __name__ == '__main__':
    unittest.main()
