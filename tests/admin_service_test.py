"""Black-box TLS tests for the host build of aawg-admin and real SD records."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, closing
import hashlib
from http.client import HTTPSConnection
import json
from pathlib import Path
import socket
import ssl
import stat
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from urllib.parse import parse_qsl, urlsplit

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'aa_wireless_dongle/package/aawg-admin/src'
PROVISION = ROOT / 'tools/admin_provision.py'
PANEL = ROOT / 'tools/admin/index.html'
ACTIVE = ROOT / 'tests/fixtures/admin/active.json'
INFO = '/api/v1/info'
REPORT = '/api/v1/report'
ENROLL = '/api/v1/enroll'
LOGOUT = '/api/v1/logout'


class AdminServiceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(build.cleanup)
        cls.binary = Path(build.name) / 'aawg-admin'
        subprocess.run(['g++', '-O2', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                        *sorted(SRC.glob('*.cpp')), '-lssl', '-lcrypto', '-lpthread',
                        '-o', cls.binary], cwd=build.name, check=True, timeout=90)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.boot = self.root / 'boot'
        self.state = self.root / 'state'
        self.boot.mkdir()
        self.state.mkdir()
        self.card = self.boot / 'aawg-admin-enroll.json'
        self.port_file = self.root / 'port'

    def provision(self, *args):
        result = subprocess.run([sys.executable, '-B', PROVISION, 'enroll', '--boot-dir',
                                 self.boot, '--bind-ip', '127.0.0.1', *args],
                                text=True, capture_output=True, check=True, timeout=5)
        uri = urlsplit(result.stdout.splitlines()[-1])
        self.assertEqual((uri.scheme, uri.netloc), ('wirelessaa-enroll', 'v1'))
        self.fields = dict(parse_qsl(uri.query, strict_parsing=True))
        record = json.loads(self.card.read_text())
        self.assertEqual(self.fields['host'], '127.0.0.1')
        self.assertEqual(self.fields['fp'], record['fingerprint_sha256'])
        self.assertEqual(self.fields['device'], record['device_id'])
        self.assertEqual(int(self.fields['port']), record['port'])
        self.tls = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        self.tls.load_verify_locations(cadata=record['cert_pem'])
        self.code = self.fields['code']

    def command(self, *args):
        # Never mistake a previous daemon's port for readiness after a reboot.
        self.port_file.unlink(missing_ok=True)
        return [self.binary, '--boot-dir', self.boot, '--state-dir', self.state,
                '--port', '0', '--port-file', self.port_file, '--web-file', PANEL, *args]

    def assert_disabled(self, *args):
        result = subprocess.run(self.command(*args), capture_output=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(self.port_file.exists())

    @contextmanager
    def serving(self, *args, report=ACTIVE):
        if report is not None:
            args = (*args, '--report-file', report)
        with subprocess.Popen(self.command(*args), stderr=subprocess.PIPE, text=True) as proc:
            try:
                deadline = time.monotonic() + 5
                while not self.port_file.exists():
                    if proc.poll() is not None:
                        self.fail(f'daemon exited at startup: {proc.stderr.read()}')
                    if time.monotonic() >= deadline:
                        self.fail('daemon failed to publish a port')
                    time.sleep(0.01)
                self.port = int(self.port_file.read_text())
                yield
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    raise
            self.assertEqual(proc.returncode, 0, proc.stderr.read())

    def connection(self):
        return HTTPSConnection(self.fields['host'], self.port, context=self.tls, timeout=6)

    def request(self, method, path, status=200, *, token=None, body=None, headers=None):
        headers = dict(headers or {})
        if token is not None:
            headers['Authorization'] = f'Bearer {token}'
        if isinstance(body, dict):
            headers.setdefault('Content-Type', 'application/json')
            body = json.dumps(body)
        with closing(self.connection()) as conn:
            conn.connect()
            der = conn.sock.getpeercert(binary_form=True)
            self.assertEqual(hashlib.sha256(der).hexdigest(), self.fields['fp'])
            conn.request(method, path, body=body, headers=headers)
            with conn.getresponse() as response:
                data = response.read()
                self.assertEqual(response.status, status, f'{method} {path}')
                return data, response.headers

    def info(self):
        body, _ = self.request('GET', INFO)
        return json.loads(body)

    def enroll(self, code=None, status=200):
        body, _ = self.request('POST', ENROLL, status,
                               body={'code': self.code if code is None else code})
        return json.loads(body)

    def assert_identity(self, data):
        self.assertEqual(data['api_version'], 1)
        self.assertEqual(data['device_id'], self.fields['device'])
        self.assertEqual(data['fingerprint_sha256'], self.fields['fp'])

    def assert_report(self, token):
        data, _ = self.request('GET', REPORT, token=token)
        self.assertEqual(data, ACTIVE.read_bytes())

    def test_normal_boot_does_not_listen(self):
        self.assert_disabled()
        self.assert_disabled('--service-mode')
        self.assertEqual(list(self.state.iterdir()), [])

    def test_invalid_card_fails_before_listening_or_saving_identity(self):
        self.provision()
        record = json.loads(self.card.read_text())
        for field, value in [('fingerprint_sha256', '0' * 64), ('code_iterations', 99999),
                             ('bind_ip', '0.0.0.0'), ('window_seconds', 1801)]:
            with self.subTest(field=field):
                self.card.write_text(json.dumps({**record, field: value}))
                result = subprocess.run(self.command(), capture_output=True, timeout=3)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertFalse(self.port_file.exists())
                self.assertEqual(list(self.state.iterdir()), [])

    def test_single_use_and_persisted_owner_on_read_only_boot(self):
        self.provision()
        original = self.card.read_bytes()
        self.card.chmod(0o400)
        self.boot.chmod(0o500)
        self.addCleanup(self.boot.chmod, 0o700)
        with self.serving():
            info = self.info()
            self.assert_identity(info)
            self.assertIs(info['enrollment_open'], True)
            self.assertIs(info['locked_out'], False)
            self.assertEqual(info['capabilities'], ['report'])
            self.request('GET', REPORT, 401)
            self.request('GET', REPORT, 401, token='0' * 64)
            reply = self.enroll(self.code.lower().replace('-', ''))
            self.assert_identity(reply)
            self.assertEqual(reply['expires_in'], 3600)
            token = reply['token']
            self.assertRegex(token, r'^[0-9a-f]{64}$')
            self.assertEqual(self.enroll(status=403)['error'], 'enrollment_closed')
            self.assert_report(token)
            for name in ('key.pem', 'cert.pem', 'state.json'):
                self.assertEqual(stat.S_IMODE((self.state / name).stat().st_mode), 0o600)
            saved = (self.state / 'state.json').read_text()
            self.assertNotIn(token, saved)
            self.assertEqual(json.loads(saved)['sessions'][0]['token_hash'],
                             hashlib.sha256(token.encode()).hexdigest())
        self.assertEqual(self.card.read_bytes(), original)
        self.assert_disabled()
        with self.serving('--service-mode'):
            info = self.info()
            self.assert_identity(info)
            self.assertIs(info['enrollment_open'], False)
            self.assertEqual(self.enroll(status=403)['error'], 'enrollment_closed')
            self.assert_report(token)
        self.assertEqual(self.card.read_bytes(), original)

    def test_concurrent_enrollment_has_only_one_winner(self):
        self.provision()
        barrier = threading.Barrier(2, timeout=5)

        def compete():
            with closing(self.connection()) as conn:
                conn.connect()
                barrier.wait()
                conn.request('POST', ENROLL, json.dumps({'code': self.code}),
                             {'Content-Type': 'application/json'})
                with conn.getresponse() as response:
                    return response.status, json.loads(response.read())

        with self.serving(), ThreadPoolExecutor(max_workers=2) as pool:
            futures = [pool.submit(compete) for _ in range(2)]
            results = sorted((f.result() for f in futures), key=lambda r: r[0])
            self.assertEqual([status for status, _ in results], [200, 403])
            self.assertEqual(results[1][1]['error'], 'enrollment_closed')
            self.assert_report(results[0][1]['token'])

    def test_failures_persist_and_lockout_recovers(self):
        self.provision()
        options = ('--max-failures', '3', '--lockout-seconds', '2')
        wrong = 'AAAA-BBBB-CCCC' if self.code != 'AAAA-BBBB-CCCC' else 'DDDD-EEEE-FFFF'
        with self.serving(*options):
            self.assertEqual(self.enroll(wrong, 401),
                             {'error': 'invalid_code', 'attempts_remaining': 2})
        with self.serving(*options):
            self.assertEqual(self.enroll(wrong, 401),
                             {'error': 'invalid_code', 'attempts_remaining': 1})
            data, headers = self.request('POST', ENROLL, 429, body={'code': wrong})
            self.assertEqual(headers['Retry-After'], '2')
            self.assertEqual(json.loads(data), {'error': 'locked_out', 'retry_after': 2})
            self.assertIs(self.info()['locked_out'], True)
            self.assertEqual(self.enroll(status=429)['error'], 'locked_out')
            time.sleep(int(headers['Retry-After']))
            self.assertIs(self.info()['locked_out'], False)
            self.assert_report(self.enroll()['token'])

    def test_session_expiry(self):
        self.provision()
        with self.serving('--session-ttl', '1'):
            session = self.enroll()
            self.assertEqual(session['expires_in'], 1)
            time.sleep(session['expires_in'])
            self.request('GET', REPORT, 401, token=session['token'])
        self.assert_disabled('--service-mode')

    def test_logout_invalidates_only_the_presented_token(self):
        self.provision()
        with self.serving():
            first = self.enroll()['token']
        self.provision('--cert', self.state / 'cert.pem', '--key', self.state / 'key.pem')
        with self.serving():
            second = self.enroll()['token']
            self.assert_report(first)
            data, _ = self.request('POST', LOGOUT, 204, token=first)
            self.assertEqual(data, b'')
            self.request('GET', REPORT, 401, token=first)
            self.request('POST', LOGOUT, 401, token=first)
            self.assert_report(second)
        with self.serving('--service-mode'):
            self.request('GET', REPORT, 401, token=first)
            self.assert_report(second)

    def test_card_revocation_survives_removal_and_allows_new_owner(self):
        self.provision()
        identity = ('--cert', self.state / 'cert.pem', '--key', self.state / 'key.pem')
        with self.serving():
            old = self.enroll()['token']
        self.provision(*identity)
        with self.serving():
            other = self.enroll()['token']
            self.assert_report(old)
            self.assert_report(other)
        subprocess.run([sys.executable, '-B', PROVISION, 'revoke', '--boot-dir', self.boot],
                       capture_output=True, check=True, timeout=5)
        self.assert_disabled()
        self.assert_disabled('--service-mode')
        # A revoke card itself suppresses startup. Remove it to prove state changed.
        self.card.unlink()
        self.assert_disabled('--service-mode')
        self.provision(*identity)
        with self.serving():
            self.request('GET', REPORT, 401, token=old)
            self.request('GET', REPORT, 401, token=other)
            self.assert_report(self.enroll()['token'])

    def test_web_panel_spans_tls_records_and_sets_security_headers(self):
        self.provision()
        with self.serving():
            data, headers = self.request('GET', '/')
            self.assertGreater(len(data), 16 * 1024)
            self.assertEqual(data, PANEL.read_bytes())
            self.assertEqual(headers['Content-Type'], 'text/html; charset=utf-8')
            self.assertEqual(headers['Cache-Control'], 'no-store')
            self.assertEqual(headers['X-Content-Type-Options'], 'nosniff')
            self.assertEqual(headers['X-Frame-Options'], 'DENY')
            self.assertEqual(headers['Referrer-Policy'], 'no-referrer')
            policy = headers['Content-Security-Policy']
            self.assertIsNotNone(policy)
            self.assertCountEqual([part.strip() for part in policy.split(';')],
                                  ["default-src 'none'", "script-src 'unsafe-inline'",
                                   "style-src 'unsafe-inline'", "connect-src 'self'",
                                   "base-uri 'none'", "form-action 'none'"])

    def test_stalled_request_does_not_block_another_client(self):
        self.provision()
        with self.serving(), closing(self.connection()) as stalled:
            stalled.connect()
            stalled.sock.sendall(b'GET /api/v1/info HTTP/1.1\r\nHost: local')
            start = time.monotonic()
            self.assert_identity(self.info())
            self.assertLess(time.monotonic() - start, 1)
            # Finish the first request to prove it was still open during the second.
            stalled.sock.sendall(b'host\r\n\r\n')
            self.assertTrue(stalled.sock.recv(256).startswith(b'HTTP/1.1 200 '))

    def test_route_method_and_input_limits(self):
        self.provision()
        with self.serving():
            for method, path, expected in [('GET', '/../../README.md', 404),
                                           ('GET', '/api/v1/../../etc/passwd', 404),
                                           ('POST', REPORT, 405), ('GET', ENROLL, 405),
                                           ('DELETE', INFO, 405)]:
                with self.subTest(method=method, path=path):
                    self.request(method, path, expected)
            self.request('POST', ENROLL, 415, body={'code': self.code},
                         headers={'Content-Type': 'text/plain'})
            payload = json.dumps({'code': self.code})
            headers = {'Content-Type': 'application/json'}
            self.request('POST', ENROLL, 413, body=payload.ljust(513), headers=headers)
            self.request('GET', INFO, 413, headers={'X-Padding': 'x' * 4096})
            for body in ('{', '{}', '{"code":42}', '{"code":"A","code":"B"}'):
                with self.subTest(body=body):
                    self.request('POST', ENROLL, 400, body=body, headers=headers)
            self.request('POST', ENROLL, body=payload.ljust(512), headers=headers)

    def test_unavailable_reports_fail_closed_and_recover(self):
        self.provision()
        path = self.root / 'report.json'
        with self.serving(report=path):
            token = self.enroll()['token']
            for case, text in [('missing', None), ('empty', ''), ('invalid', '{'),
                               ('missing version', '{}'),
                               ('wrong version', '{"api_version":2}'),
                               ('too large', ACTIVE.read_text().ljust(8193))]:
                with self.subTest(case=case):
                    if text is not None:
                        path.write_text(text)
                    data, _ = self.request('GET', REPORT, 503, token=token)
                    self.assertEqual(json.loads(data)['error'], 'report_unavailable')
            path.write_bytes(ACTIVE.read_bytes())
            self.assert_report(token)

    def test_report_command_timeout_and_recovery(self):
        self.provision()
        script = self.root / 'diagnostics'
        script.write_text('''#!/bin/sh
[ "$1" = "--report" ] || exit 1
cd "$(dirname "$0")" || exit 1
if [ -f slow ]; then exec sleep 30; fi
exec cat active.json
''')
        script.chmod(0o700)
        (self.root / 'active.json').write_bytes(ACTIVE.read_bytes())
        with self.serving('--report-cmd', script, report=None):
            token = self.enroll()['token']
            self.assert_report(token)
            slow = self.root / 'slow'
            slow.touch()
            start = time.monotonic()
            data, _ = self.request('GET', REPORT, 503, token=token)
            elapsed = time.monotonic() - start
            self.assertGreaterEqual(elapsed, 2.5)
            self.assertLess(elapsed, 6)
            self.assertEqual(json.loads(data)['error'], 'report_unavailable')
            slow.unlink()
            self.assert_report(token)

    def test_report_validation_rejects_incomplete_json_and_accepts_leading_space(self):
        self.provision()
        report_file = self.root / 'dynamic-report.json'
        report_file.write_bytes(b'  \n' + ACTIVE.read_bytes() + b'\n')
        with self.serving(report=report_file):
            token = self.enroll()['token']
            data, _ = self.request('GET', REPORT, 200, token=token)
            self.assertEqual(json.loads(data), json.loads(ACTIVE.read_text()))

            bad_payloads = [
                '{"api_version":1}',
                '{"api_version":1,"capabilities":[3],"status":{"state":"active"},"events":[]}',
                '{"api_version":1,"capabilities":["report"],"status":{},"events":[]}',
                '{"api_version":1,"capabilities":["report"],"status":{"state":"active"},'
                '"events":[{"attempt":-1,"elapsed_ms":0,"step":"begin"}]}',
                json.dumps({
                    'api_version': 1, 'capabilities': ['report'],
                    'status': {'state': 'active'},
                    'events': [{'attempt': 1, 'elapsed_ms': i, 'step': 'begin'} for i in range(33)],
                }),
            ]
            for payload in bad_payloads:
                with self.subTest(payload=payload[:60]):
                    report_file.write_text(payload)
                    body, _ = self.request('GET', REPORT, 503, token=token)
                    self.assertEqual(json.loads(body)['error'], 'report_unavailable')

    def test_clock_rollback_and_excessive_pbkdf2_rejected(self):
        self.provision()
        with self.serving():
            token = self.enroll()['token']
            self.assert_report(token)
        # Simulate clock rollback: issued_at in the future and inflated remaining TTL.
        state_path = self.state / 'state.json'
        saved = json.loads(state_path.read_text())
        self.assertEqual(len(saved['sessions']), 1)
        saved['sessions'][0]['issued_at'] = int(time.time()) + 5000
        saved['sessions'][0]['expires_at'] = int(time.time()) + 8600
        state_path.write_text(json.dumps(saved))
        # Daemon must drop the rolled-back session and refuse to listen in --service-mode.
        self.assert_disabled('--service-mode')
        self.assertEqual(json.loads(state_path.read_text())['sessions'], [])

        # Excessive PBKDF2 iterations must fail startup validation.
        self.provision()
        card = json.loads((self.boot / 'aawg-admin-enroll.json').read_text())
        card['code_iterations'] = 10_000_000
        (self.boot / 'aawg-admin-enroll.json').write_text(json.dumps(card))
        bad = subprocess.run(self.command(), capture_output=True, timeout=5)
        self.assertNotEqual(bad.returncode, 0)

    def test_http_grammar_requires_host_and_rejects_control_chars(self):
        self.provision()
        with self.serving():
            for raw in [
                b'GET /api/v1/info HTTP/1.1\r\n\r\n',
                b'GET /api/v1/info HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Test: bad\x07val\r\n\r\n',
            ]:
                with self.subTest(raw=raw):
                    with socket.create_connection(('127.0.0.1', self.port), timeout=5) as sock:
                        with self.tls.wrap_socket(sock, server_hostname='127.0.0.1') as tls:
                            tls.sendall(raw)
                            reply = b''
                            while chunk := tls.recv(4096):
                                reply += chunk
                    self.assertTrue(reply.startswith(b'HTTP/1.1 400 '), reply[:40])

    def test_size_optimized_build_succeeds(self):
        out = self.root / 'aawg-admin-os'
        subprocess.run(
            ['g++', '-Os', '-std=c++17', '-Wall', '-Wextra', '-Werror',
             *(str(p) for p in sorted(SRC.glob('*.cpp'))),
             '-lssl', '-lcrypto', '-lpthread', '-o', str(out)],
            check=True, capture_output=True, text=True,
        )
        self.assertTrue(out.exists())


if __name__ == '__main__':
    unittest.main()
