"""Contract tests for the offline admin snapshot on either host or BusyBox ash."""
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'aa_wireless_dongle/package/aawg/src'
FIXTURES = ROOT / 'tests/fixtures/admin'
SHELL = shlex.split(os.environ.get('ADMIN_SHELL', 'sh'))


def event(step, ms=0, attempt=1, code=0):
    return f'Connection attempt={attempt} elapsed_ms={ms} step={step} code={code}'


class ReportTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.log = self.root / 'messages'
        self.log.touch()
        self.incident = self.root / 'last-incident.json'
        script = (SRC / 'aawgd-diagnostics').read_text()
        # Deploy the unmodified parser with a private test log and incident folder.
        self.assertIn('--report', script)
        self.script = self.root / 'diagnostics'
        self.script.write_text(script.replace('/var/log/messages', str(self.log))
                               .replace('/usr/share/aawg', str(SRC))
                               .replace('/persist', str(self.root)))

    def write(self, *messages):
        self.log.write_text(''.join(f'Jan 1 11:34:57 private user.info aawgd[17]: {m}\n'
                                    for m in messages))

    def command(self, *args, check=True):
        return subprocess.run([*SHELL, self.script, *args], check=check,
                              capture_output=True, timeout=5, text=True)

    def report(self):
        output = self.command('--report').stdout
        self.assertLessEqual(len(output), 8192)
        return json.loads(output)

    def test_examples_are_reproducible_without_network_or_version_metadata(self):
        for state in ('active', 'connecting', 'error', 'disconnected', 'unknown'):
            with self.subTest(state=state):
                sample = json.loads((FIXTURES / f'{state}.json').read_text())
                sample.pop('version', None)
                lines = [event(e['step'], e['elapsed_ms'], e['attempt'], e['code'])
                         for e in sample['events']]
                if state == 'active':
                    lines += ['Proxy priority: requested=5 socket=5 queue=unknown set_errno=0 '
                              'read_errno=0 attempt=1 elapsed_ms=2745',
                              'Proxy TCP: rtt_us=2460 unacked=1 pi_retrans_total=2 '
                              'attempt=1 elapsed_ms=18426']
                self.write(*lines)
                self.assertEqual(self.report(), sample)
        self.assertFalse(self.incident.exists())

    def test_rotating_buffer_and_sensitive_input(self):
        # Both malformed fields and trailing data on an otherwise valid line.
        self.write(*[event('bluetooth', i) for i in range(60)],
                   'Phone PRIVATE-NAME 01:23:45:67:89:ab',
                   'AAWG_WIFI_PASSWORD=PRIVATE-PASS ssh-ed25519 PRIVATE-KEY',
                   event('wifi_timeout', '9abc'), event('PRIVATE-STEP'),
                   event('wifi_rejected', code='-3,"owner":"PRIVATE"'),
                   event('usb_start') + ' PRIVATE-TAIL',
                   'Proxy TCP: rtt_us=PRIVATE unacked=0 pi_retrans_total=1 '
                   'attempt=1 elapsed_ms=59')
        doc = self.report()
        self.assertEqual([e['elapsed_ms'] for e in doc['events']], list(range(28, 60)))
        self.assertNotIn('PRIVATE', json.dumps(doc))
        self.assertNotIn('01:23:45:67:89:ab', json.dumps(doc))
        self.write(event('bluetooth'), 'x' * 70000)
        self.assertEqual(self.report()['events'], [])

    def test_late_wifi_failure_is_advisory_and_new_attempt_clears_metrics(self):
        self.write(event('begin'), event('tcp_accepted', 10), event('first_usb_to_tcp', 11),
                   event('first_tcp_to_usb', 12), event('wifi_timeout', 13),
                   event('usb_configured', 14),
                   'Proxy TCP: rtt_us=1000 unacked=0 pi_retrans_total=5 attempt=1 elapsed_ms=24')
        doc = self.report()
        self.assertEqual(doc['status']['state'], 'active')
        self.assertEqual(doc['metrics']['rtt_us'], 1000)
        with self.log.open('a') as log:
            log.write('aawgd: ' + event('begin', attempt=2, code=2) + ' boot_ms=6123\n')
        doc = self.report()
        self.assertEqual(doc['status']['phase'], 'usb')
        self.assertEqual(doc['status']['last_error'], 'wifi_timeout')
        self.assertNotIn('metrics', doc)

    def test_profile_close_after_tcp_never_claims_wifi_failure(self):
        self.write(event('begin'), event('tcp_accepted', 10), event('wifi_closed_after_tcp', 11))
        doc = self.report()
        self.assertNotIn('last_error', doc['status'])
        self.assertEqual(doc['status']['phase'], 'usb')
        self.assertEqual(doc['events'][-1]['step'], 'wifi_closed_after_tcp')

    def test_stats_recover_activity_after_log_rotation(self):
        def stats(direction, count):
            return (f'Proxy stats {direction}: window_ms=5000 read_calls=1 read_bytes=12 '
                    'read_wait_max_us=201 read_wait_ge20ms=0 write_calls=1 '
                    f'write_bytes={count} write_max_us=5 write_ge20ms=0 '
                    'attempt=2 elapsed_ms=12000')
        self.write(stats('USB->TCP', 12), stats('TCP->USB', 0))
        self.assertNotEqual(self.report()['status']['state'], 'active')
        self.write(stats('USB->TCP', 12), stats('TCP->USB', 12))
        self.assertEqual(self.report()['status']['state'], 'active')
        self.write(stats('USB->TCP', 12), stats('TCP->USB', 12),
                   event('usb_disconnected', 12001, attempt=2),
                   stats('TCP->USB', 12), stats('USB->TCP', 12))
        self.assertEqual(self.report()['status']['state'], 'disconnected')

    def test_stall_does_not_infer_disconnection(self):
        self.write(event('first_usb_to_tcp'), event('first_tcp_to_usb'),
                   'Proxy stall TCP->USB operation=partial_frame age_ms=3197 '
                   'attempt=1 elapsed_ms=8123')
        doc = self.report()
        self.assertEqual(doc['status']['state'], 'active')
        self.assertEqual(doc['events'][-1]['step'], 'partial_frame')
        self.assertEqual(doc['events'][-1]['code'], 3197)

    def test_incident_only_on_request_and_atomic_replacement(self):
        self.write(event('wifi_rejected', code=-3), 'path=PRIVATE')
        self.command('--save-incident')
        first = self.incident.read_text()
        self.assertEqual(self.incident.stat().st_mode & 0o777, 0o600)
        self.assertNotIn('PRIVATE', first)
        self.assertEqual(self.report(), json.loads(first))
        self.log.unlink()
        self.assertNotEqual(self.command('--save-incident', check=False).returncode, 0)
        self.assertEqual(self.incident.read_text(), first)
        self.write(event('begin'))
        self.command('--save-incident')
        self.assertNotEqual(self.incident.read_text(), first)
        self.command('--clear-incident')
        self.assertFalse(self.incident.exists())
        self.command('--clear-incident')

    def test_reject_unknown_flags_and_extra_paths_without_raw_fallback(self):
        for args in (('--reports',), ('--save-incident', '/tmp/other'), ('--report', 'extra')):
            result = self.command(*args, check=False)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(result.stdout, '')


if __name__ == '__main__':
    unittest.main()
