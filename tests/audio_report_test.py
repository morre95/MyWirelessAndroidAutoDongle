"""Audio snapshots exclude identifiers, credentials and unrelated kernel logs."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / 'aa_wireless_dongle/package/aawg/src/aawgd-diagnostics'


class AudioReport(unittest.TestCase):
    def test_selected_counters_and_logs(self):
        with tempfile.TemporaryDirectory() as path:
            root = Path(path)
            conf = root / 'hostapd.conf'
            conf.write_text('channel=36\nwmm_enabled=1\nwpa_passphrase=SECRET\n')
            log = root / 'messages'
            log.write_text('aawgd[9]: Connection attempt=1 elapsed_ms=0 step=begin code=1\n'
                           'aawgd[9]: Proxy priority: requested=5 socket=5 queue=unknown\n'
                           'aawgd[9]: Proxy stats TCP->USB: window_ms=5002\n'
                           'aawgd[9]: Path: SECRET\n')
            iw = root / 'iw'
            iw.write_text('#!/bin/sh\necho "Station SECRET"\necho "  tx retries: 22"\n'
                          'echo "  signal: -41 dBm"\necho "  channel 36 (5180 MHz)"\n')
            iw.chmod(0o700)
            source = SCRIPT.read_text().replace('/var/run/hostapd.conf', str(conf))
            source = source.replace('/var/log/messages', str(log))
            self.assertIn('--audio', source)
            report = subprocess.check_output(['sh', '-c', source, 'snapshot', '--audio'],
                                             env=dict(os.environ, PATH=path+':'+os.environ['PATH']),
                                             text=True)
            for field in ('wmm_enabled=1', '5180 MHz', 'step=begin', 'socket=5',
                          'queue=unknown', 'tx retries: 22', 'signal: -41', 'window_ms=5002'):
                self.assertIn(field, report)
            self.assertNotIn('SECRET', report)


if __name__ == '__main__':
    unittest.main()
