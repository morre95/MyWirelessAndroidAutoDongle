"""Linux DHU bench, with temporary USB metadata and an offline emulator stand-in."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

BENCH = Path(__file__).resolve().parents[1] / 'tools/dhu'
sys.path.insert(0, str(BENCH))
import bench


class BenchTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def gadget(self, name='2-1', product='AA Wireless Dongle', pid='4ee1'):
        port = self.root / name
        port.mkdir(exist_ok=True)
        for key, value in [('idVendor', '18d1'), ('idProduct', pid), ('product', product)]:
            (port / key).write_text(value + '\n')

    def test_phone_with_matching_google_id_is_not_a_dongle(self):
        self.gadget(product='Phone')
        with self.assertRaises(ValueError):
            bench.dongle_port(self.root)
        self.gadget()
        self.assertEqual(bench.dongle_port(self.root), '2-1')
        self.gadget('3-1')
        with self.assertRaises(ValueError):
            bench.dongle_port(self.root)
        self.assertEqual(bench.dongle_port(self.root, '3-1'), '3-1')

    def test_accessory_must_be_on_same_port(self):
        self.gadget(pid='2d00')
        self.assertTrue(bench.accessory(self.root, '2-1'))
        self.assertFalse(bench.accessory(self.root, '2-2'))
        self.gadget(product='Phone', pid='2d00')
        self.assertFalse(bench.accessory(self.root, '2-1'))

    def run_bench(self, *args):
        return subprocess.run([sys.executable, str(BENCH / 'bench.py'), *args],
                              cwd=self.root, text=True, input='s\nh\nd\nq\n',
                              capture_output=True, timeout=6)

    def test_missing_dhu(self):
        result = self.run_bench('reference', '--dhu', './absent')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('desktop-head-unit', result.stderr)

    def test_reference_never_reports_dongle_success(self):
        binary = self.root / 'desktop-head-unit'
        binary.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > args\nread command\n')
        binary.chmod(0o700)
        result = self.run_bench('reference', '--dhu', str(binary), '--device-id',
                                'private', '--profile', '720p')
        self.assertEqual(result.returncode, 0, result.stderr)
        args = (self.root / 'args').read_text()
        self.assertIn('--usb=private', args)
        self.assertIn('720p.ini', args)
        report = next(self.root.glob('*.json')).read_text()
        self.assertNotIn('private', report)
        data = json.loads(report)
        self.assertEqual(data['mode'], 'reference')
        self.assertNotIn('pass', data)
        self.assertEqual([e['event'] for e in data['events']],
                         ['start', 'stutter', 'disconnect', 'stop'])
        self.assertEqual(data['events'][0]['ms'], 0)

    def test_car_mode_works_without_sdk(self):
        result = self.run_bench('car')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(next(self.root.glob('*.json')).read_text())['mode'], 'car')


if __name__ == '__main__':
    unittest.main()
