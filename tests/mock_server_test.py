"""Only a fixed set of bundled test reports can be served to the debug app."""
from http.client import HTTPConnection
from http.server import HTTPServer
from pathlib import Path
import sys
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import admin_mock


class MockServer(unittest.TestCase):
    def test_only_local_address_and_known_fixture(self):
        for addr in ('0.0.0.0', '8.8.8.8', 'example.com', '172.32.0.1'):
            with self.assertRaises(ValueError):
                admin_mock.local(addr)
        self.assertEqual(admin_mock.local('192.168.3.2'), '192.168.3.2')
        with self.assertRaises(ValueError):
            admin_mock.handler('../../private')

    def test_report_and_no_writes(self):
        server = HTTPServer(('127.0.0.1', 0), admin_mock.handler('active'))
        self.addCleanup(server.server_close)
        worker = threading.Thread(target=server.serve_forever)
        worker.start()
        self.addCleanup(worker.join)
        self.addCleanup(server.shutdown)
        for method, path, status in [('GET', '/api/v1/report', 200), ('GET', '/', 404),
                                     ('GET', '/../../README.md', 404), ('POST', '/api/v1/report', 501)]:
            conn = HTTPConnection(*server.server_address, timeout=2)
            conn.request(method, path)
            response = conn.getresponse()
            self.assertEqual(response.status, status)
            if status == 200:
                self.assertEqual(response.getheader('Content-Type'), 'application/json')
                self.assertEqual(response.read(), (admin_mock.DIR / 'active.json').read_bytes())
            conn.close()


if __name__ == '__main__':
    unittest.main()
