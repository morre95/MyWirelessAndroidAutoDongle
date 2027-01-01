"""Feed actual RFCOMM launcher code synthetic framed phone replies over a socket pair."""
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

SRC = Path(__file__).resolve().parents[1] / 'aa_wireless_dongle/package/aawg/src'
HARNESS = r'''
#include <cassert>
#include <iterator>
#include <iostream>
#include "wirelessLauncher.h"
int main(int argc, char**) {
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    const std::string replies(std::istreambuf_iterator<char>(std::cin), {});
    assert(write(pair[0], replies.data(), replies.size()) == (ssize_t) replies.size());
    if (argc == 1) shutdown(pair[0], SHUT_WR);
    Connection::instance().begin(ConnectionStrategy::PHONE_FIRST);
    AAWirelessLauncher(pair[1]).launch({0, 50000});
    close(pair[0]);
    close(pair[1]);
}
'''


def message(kind, payload=b''):
    return struct.pack('!HH', len(payload), kind) + payload


INFO = message(2)
START = message(7, b'\x18\x00')
CONNECTED = message(6, b'\x08\x00')


class WifiReplies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        root = Path(tmp.name)
        cls.binary = root / 'launch'
        subprocess.run(['protoc', '-I', SRC, f'--cpp_out={root}',
                        *sorted((SRC / 'proto').glob('*.proto'))], check=True)
        harness = root / 'main.cpp'
        harness.write_text(HARNESS)
        libs = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'protobuf-lite'],
                                       text=True).split()
        subprocess.run(['g++', '-std=c++17', '-pthread', '-I', root, '-I', SRC, harness,
                        SRC / 'common.cpp', *sorted((root / 'proto').glob('*.cc')),
                        '-o', cls.binary, *libs], check=True)

    def launch(self, data, keep_open=False):
        result = subprocess.run([self.binary] + (['wait'] if keep_open else []),
                                input=data, capture_output=True, check=True, timeout=3,
                                env={'AAWG_WIFI_PASSWORD': 'secretvalue'})
        log = result.stderr.decode()
        self.assertNotIn('secretvalue', log)
        return log

    def test_success_and_early_start(self):
        for frames in (INFO + START + CONNECTED, START + INFO + CONNECTED,
                       INFO + CONNECTED + START):
            log = self.launch(frames)
            self.assertIn('step=wifi_start_ok', log)
            self.assertIn('step=wifi_connected', log)
            self.assertIn('step=wifi_info_sent', log)

    def test_phone_reported_failure(self):
        log = self.launch(INFO + START + message(6, b'\x08\xfd' + b'\xff'*8 + b'\x01'))
        self.assertIn('step=wifi_rejected code=-3', log)
        self.assertNotIn('step=wifi_connected', log)

    def test_unknown_status_or_missing_field(self):
        for payload in (b'\x08\x76', b'', b'\x10\x00'):
            log = self.launch(INFO + START + message(6, payload))
            self.assertIn('step=wifi_unknown', log)
            self.assertNotIn('step=wifi_connected', log)

    def test_bad_frame_and_timeout(self):
        self.assertIn('step=wifi_malformed', self.launch(INFO + START + message(6, b'\x08')))
        self.assertIn('step=wifi_truncated', self.launch(INFO + START + CONNECTED[:-1]))
        self.assertIn('step=wifi_timeout', self.launch(INFO + START, keep_open=True))


if __name__ == '__main__':
    unittest.main()
