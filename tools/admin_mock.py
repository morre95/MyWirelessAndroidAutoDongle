#!/usr/bin/env python3
"""Serve one synthetic v1 report for the Flutter debug network probe."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import ipaddress
from pathlib import Path

DIR = Path(__file__).resolve().parents[1] / 'tests/fixtures/admin'
CASES = ('active', 'connecting', 'error', 'disconnected', 'unknown', 'incompatible')


def local(host):
    address = ipaddress.IPv4Address(host)
    if host == '127.0.0.1' or any(address in ipaddress.ip_network(net)
                                  for net in ('10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16')):
        return host
    raise ValueError('Specify loopback or one private IPv4 interface')


def handler(scenario):
    if scenario not in CASES:
        raise ValueError('Unknown test fixture')
    payload = (DIR / (scenario + '.json')).read_bytes()

    class ReportHandler(BaseHTTPRequestHandler):
        timeout = 5

        def do_GET(self):
            if self.path != '/api/v1/report':
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(payload)))
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            self.wfile.write(payload)

    return ReportHandler


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('scenario', choices=CASES)
    parser.add_argument('--bind', type=local, default='127.0.0.1')
    args = parser.parse_args()
    with ThreadingHTTPServer((args.bind, 8765), handler(args.scenario)) as server:
        print(f'{args.scenario} fixture at http://{args.bind}:8765/api/v1/report')
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
