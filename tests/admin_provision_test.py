"""SD-card enrollment and revocation contracts, exercised through the CLI."""
import hashlib
import json
from pathlib import Path
import ssl
import stat
import subprocess
import sys
import tempfile
import unittest
from urllib.parse import parse_qs, urlsplit

PROVISION = Path(__file__).resolve().parents[1] / 'tools/admin_provision.py'


class ProvisionTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.boot = Path(tmp.name)
        self.card = self.boot / 'aawg-admin-enroll.json'

    def command(self, *args, check=True):
        return subprocess.run([sys.executable, '-B', PROVISION, *args, '--boot-dir', self.boot],
                              check=check, capture_output=True, text=True, timeout=5)

    def enroll(self, *args):
        summary = json.loads(self.command('enroll', '--json', *args).stdout)
        return summary, json.loads(self.card.read_text())

    def test_printed_uri_matches_private_record_without_plaintext_code(self):
        output = self.command('enroll', '--bind-ip', '127.0.0.1', '--port', '9443').stdout
        uri = urlsplit(output.splitlines()[-1])
        self.assertEqual((uri.scheme, uri.netloc, uri.path, uri.fragment),
                         ('wirelessaa-enroll', 'v1', '', ''))
        fields = parse_qs(uri.query, strict_parsing=True)
        raw = self.card.read_text()
        record = json.loads(raw)
        self.assertEqual(stat.S_IMODE(self.card.stat().st_mode), 0o600)
        self.assertEqual(record['schema_version'], 1)
        self.assertEqual(record['action'], 'enroll')
        self.assertRegex(record['device_id'], r'^[0-9a-f]{16}$')
        self.assertRegex(record['enrollment_id'], r'^[0-9a-f]{32}$')

        code, = fields['code']
        self.assertRegex(code, r'^[A-HJ-NP-Z2-9]{4}(-[A-HJ-NP-Z2-9]{4}){2}$')
        normalized = code.replace('-', '')
        self.assertNotIn(normalized, raw.upper().replace('-', '').replace(' ', ''))
        self.assertNotIn('code', record)
        self.assertGreaterEqual(record['code_iterations'], 100000)
        salt = bytes.fromhex(record['code_salt_hex'])
        self.assertEqual(len(salt), 16)
        digest = hashlib.pbkdf2_hmac('sha256', normalized.encode(), salt,
                                     record['code_iterations'])
        self.assertEqual(digest.hex(), record['code_hash_hex'])

        der = ssl.PEM_cert_to_DER_cert(record['cert_pem'])
        fingerprint = hashlib.sha256(der).hexdigest()
        self.assertEqual(record['fingerprint_sha256'], fingerprint)
        self.assertEqual(fields, {'host': ['127.0.0.1'], 'port': ['9443'],
                                  'device': [record['device_id']], 'fp': [fingerprint],
                                  'code': [code]})

    def test_local_addresses_and_inclusive_limits(self):
        for host, port, window in [('127.0.0.1', 1, 60), ('10.0.0.1', 65535, 1800),
                                   ('172.16.0.1', 8443, 60), ('172.31.255.254', 1, 1800),
                                   ('192.168.1.1', 443, 600)]:
            with self.subTest(host=host):
                _, record = self.enroll('--bind-ip', host, '--port', str(port),
                                        '--window-seconds', str(window))
                self.assertEqual((record['bind_ip'], record['port'], record['window_seconds']),
                                 (host, port, window))

    def test_rejects_unsafe_settings_before_writing(self):
        for flag, values in [
            ('--bind-ip', ['0.0.0.0', '8.8.8.8', '172.32.0.1', '172.15.0.1',
                           '127.0.0.2', '010.0.0.1', '::1']),
            ('--port', ['0', '65536']),
            ('--window-seconds', ['59', '1801']),
            ('--device-id', ['short', 'z' * 16]),
        ]:
            for value in values:
                with self.subTest(flag=flag, value=value):
                    result = self.command('enroll', flag, value, check=False)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertFalse(self.card.exists())

    def test_reopening_preserves_identity_and_renews_code(self):
        first, record = self.enroll()
        cert, key = self.boot / 'cert.pem', self.boot / 'key.pem'
        cert.write_text(record['cert_pem'])
        key.write_text(record['key_pem'])
        second, reopened = self.enroll('--cert', cert, '--key', key)
        for field in ('device_id', 'fingerprint_sha256'):
            self.assertEqual(reopened[field], record[field])
            self.assertEqual(second[field], record[field])
        self.assertNotEqual(first['code'], second['code'])
        for field in ('enrollment_id', 'code_salt_hex', 'code_hash_hex'):
            self.assertNotEqual(reopened[field], record[field])

    def test_invalid_identity_does_not_replace_existing_record(self):
        _, other = self.enroll()
        _, record = self.enroll('--device-id', '1' * 16)
        cert, key, wrong_key = (self.boot / name for name in ('cert', 'key', 'other'))
        cert.write_text(record['cert_pem'])
        key.write_text(record['key_pem'])
        wrong_key.write_text(other['key_pem'])
        before = self.card.read_bytes()
        for args in [('--cert', cert), ('--key', key), ('--cert', cert, '--key', wrong_key),
                     ('--cert', cert, '--key', key, '--device-id', '2' * 16)]:
            with self.subTest(args=args):
                result = self.command('enroll', *args, check=False)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(self.card.read_bytes(), before)

    def test_reused_cert_requires_matching_ip_san_and_export_cert_omits_key(self):
        exported = self.boot / 'public.pem'
        summary, record = self.enroll('--bind-ip', '127.0.0.1', '--export-cert', exported)
        self.assertEqual(summary['cert_file'], str(exported))
        self.assertEqual(exported.read_text(), record['cert_pem'])
        self.assertNotIn('PRIVATE KEY', exported.read_text())

        cert, key = self.boot / 'only-loopback.pem', self.boot / 'only-loopback.key'
        cert.write_text(record['cert_pem'])
        key.write_text(record['key_pem'])
        before = self.card.read_bytes()
        # Cert only has SAN IP:127.0.0.1; requesting 10.0.0.1 must fail.
        result = self.command('enroll', '--bind-ip', '10.0.0.1',
                              '--cert', cert, '--key', key, check=False)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertEqual(self.card.read_bytes(), before)

    def test_revocation_replaces_enrollment_with_unique_private_record(self):
        self.enroll()
        ids = set()
        for _ in range(2):
            self.command('revoke')
            self.assertEqual(stat.S_IMODE(self.card.stat().st_mode), 0o600)
            record = json.loads(self.card.read_text())
            revocation = record['revocation_id']
            self.assertRegex(revocation, r'^[0-9a-f]{32}$')
            self.assertEqual(record, {'schema_version': 1, 'action': 'revoke',
                                      'revocation_id': revocation})
            ids.add(revocation)
        self.assertEqual(len(ids), 2)


if __name__ == '__main__':
    unittest.main()
