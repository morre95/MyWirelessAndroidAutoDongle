"""Drive the real USB manager with synthetic uevents and temporary configfs files."""
from pathlib import Path
import subprocess
import tempfile
import unittest

SRC = Path(__file__).resolve().parents[1] / 'aa_wireless_dongle/package/aawg/src'
HARNESS = r'''
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <future>
#include <sys/socket.h>
#include <unistd.h>
#include "connection.h"
#include "uevent.h"
#include "usb.h"
using namespace std::chrono_literals;

Logger::Logger() {}
Logger::~Logger() {}
Logger* Logger::instance() {
    static Logger logger;
    return &logger;
}
void Logger::info(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
}

// The same two android_usb devices and ordering as the Radxa AOA capture.
static std::function<bool(UeventEnv)> dispatch;
UeventMonitor& UeventMonitor::instance() {
    static UeventMonitor monitor;
    return monitor;
}
void UeventMonitor::addHandler(std::function<bool(UeventEnv)> handler) {
    assert(!dispatch);
    dispatch = std::move(handler);
}
void start(const char* seq = "101") {
    assert(!dispatch({{"DEVNAME", "usb_accessory"}, {"ACCESSORY", "START"}, {"SEQNUM", seq}}));
}
void state(const char* value, const char* device = "android0", const char* seq = "102") {
    assert(!dispatch({{"SUBSYSTEM", "android_usb"}, {"USB_STATE", value}, {"SEQNUM", seq},
                      {"DEVPATH", std::string("/devices/virtual/android_usb/") + device}}));
}
bool bound(const char* name) {
    std::ifstream input(std::string("sys/kernel/config/usb_gadget/") + name + "/UDC");
    std::string value;
    return std::getline(input, value) && value == "controller";
}
void await(const char* name, bool enabled = true) {
    for (unsigned i = 0; i < 500 && bound(name) != enabled; ++i) std::this_thread::sleep_for(2ms);
    assert(bound(name) == enabled);
}
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string test = argv[1];
    auto& usb = UsbManager::instance();
    usb.init();
    const bool usbFirst = test.find("usb-first") == 0;
    Connection::instance().begin(usbFirst ? ConnectionStrategy::USB_FIRST :
                                            ConnectionStrategy::PHONE_FIRST);
    int peer[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, peer) == 0);
    auto run = std::async(std::launch::async, [&] {
        auto timeout = usbFirst ? 0ms :
                       test == "retry" || test == "timeout" ? 80ms : 1500ms;
        return usb.enableDefaultAndWaitForAccessory(timeout, peer[0]);
    });
    if (test == "usb-first-bind-error") {
        assert(!run.get());
        usb.disableGadget();
        return 0;
    }
    await("default");
    if (test == "timeout") {
        assert(!run.get());
        start();
        assert(!bound("accessory"));
    } else if (test == "usb-first-cancel") {
        usb.disableGadget();
        assert(!run.get());
        start();
        assert(!bound("accessory"));
    } else if (test == "peer") {
        assert(write(peer[1], "x", 1) == 1);
        assert(close(peer[1]) == 0);
        peer[1] = -1;
        assert(run.wait_for(700ms) == std::future_status::ready && !run.get());
        char c;
        assert(read(peer[0], &c, 1) == 1 && c == 'x');
    } else {
        state("CONFIGURED", "android1");
        start("99"); // queued before this attempt
        if (test == "usb-first") {
            state("DISCONNECTED", "android1"); // standby before a START request
            assert(run.wait_for(250ms) == std::future_status::timeout);
            assert(bound("default"));
        } else if (test == "retry") {
            await("default", false);
            await("default");
        }
        start();
        start(); // duplicate
        if (test == "usb-first-accessory-error" || test == "usb-first-cancel-switch") {
            if (test == "usb-first-cancel-switch") {
                await("default", false);
                usb.disableGadget();
            }
            assert(!run.get());
            state("CONFIGURED");
            usb.disableGadget();
            assert(!bound("accessory"));
            return 0;
        }
        await("accessory");
        state("DISCONNECTED", "android1");
        state("CONFIGURED", "android1");
        state("CONFIGURED", "android0", "99");
        if (test == "passive") {
            assert(run.get()); // return at switch even if CONFIGURED is late
            state("CONFIGURED");
        } else if (test == "usb-first-cancel-config") {
            usb.disableGadget();
            state("CONFIGURED");  // late after cancellation
            assert(!run.get());
        } else if (test == "disconnect" || test == "usb-first-disconnect") {
            state("DISCONNECTED");
            state("CONFIGURED");  // late after unplug
            assert(!run.get());
        } else if (test == "missing" || test == "usb-first-missing") {
            assert(!run.get());
        } else {
            assert(run.wait_for(15ms) == std::future_status::timeout);
            state("CONFIGURED");
            state("CONFIGURED");
            assert(run.get());
        }
    }
    usb.disableGadget();
    start();
    state("CONFIGURED");
    assert(!bound("accessory") && !bound("default"));
    close(peer[0]);
    if (peer[1] >= 0) close(peer[1]);
}
'''


class UsbHandshake(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        cls.binary = cls.root / 'usb-test'
        harness = cls.root / 'main.cpp'
        harness.write_text(HARNESS)
        source = (SRC / 'usb.cpp').read_text().replace('"/sys/', '"sys/')
        source = source.replace('configTimeout = 5s', 'configTimeout = 120ms')
        source = source.replace('retryTimeout = 10s', 'retryTimeout = 400ms')
        cpp = cls.root / 'usb.cpp'
        cpp.write_text(source)
        subprocess.run(['g++', '-std=c++17', '-pthread', '-Wall', '-Wextra', '-Werror',
                        '-I', SRC, cpp, harness, '-o', cls.binary], check=True)

    def case(self, name, retry='1'):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / 'sys'
            (root / 'class/udc/controller').mkdir(parents=True)
            for gadget in ['accessory', 'default']:
                (root / 'kernel/config/usb_gadget' / gadget).mkdir(parents=True)
            (root / 'kernel/uevent_seqnum').write_text('100\n')
            # A directory in place of a regular attribute forces fopen to fail.
            if name in ('usb-first-bind-error', 'usb-first-accessory-error'):
                which = 'default' if name == 'usb-first-bind-error' else 'accessory'
                (root / 'kernel/config/usb_gadget' / which / 'UDC').mkdir()
            result = subprocess.run([self.binary, name], cwd=directory, timeout=4,
                                    capture_output=True, text=True,
                                    env={'AAWG_USB_RETRY': retry} if retry else {})
        self.assertEqual(result.returncode, 0, result.stderr)
        return [s.split()[0] for s in result.stderr.split('step=')[1:]]

    def test_default_and_invalid_remain_passive(self):
        for value in (None, '0', '1x'):
            self.assertEqual(self.case('passive', value), ['begin', 'usb_start', 'usb_configured'])

    def test_delayed_start_with_one_retry(self):
        self.assertEqual(self.case('retry'), ['begin', 'usb_start_timeout', 'usb_retry',
                                              'usb_start', 'usb_configured'])

    def test_optional_retry_is_bounded_and_late_starts_ignored(self):
        self.assertEqual(self.case('timeout', None), ['begin', 'usb_start_timeout'])
        self.assertEqual(self.case('timeout'), ['begin', 'usb_start_timeout', 'usb_retry',
                                                'usb_start_timeout'])

    def test_missing_activation_uses_separate_deadline(self):
        self.assertEqual(self.case('missing'), ['begin', 'usb_start', 'usb_config_timeout',
                                                'usb_retry', 'usb_start_timeout'])

    def test_disconnect_before_configuration(self):
        self.assertEqual(self.case('disconnect'), ['begin', 'usb_start', 'usb_disconnected'])
        self.assertEqual(self.case('usb-first-disconnect'), ['begin', 'usb_start', 'usb_disconnected'])

    def test_usb_first_waits_until_requested_or_cancelled(self):
        self.assertEqual(self.case('usb-first'), ['begin', 'usb_start', 'usb_configured'])
        self.assertEqual(self.case('usb-first-missing'), ['begin', 'usb_start', 'usb_config_timeout'])
        self.assertEqual(self.case('usb-first-cancel'), ['begin'])

    def test_usb_first_cancel_after_start_ignores_late_configuration(self):
        self.assertEqual(self.case('usb-first-cancel-switch'), ['begin', 'usb_start'])
        self.assertEqual(self.case('usb-first-cancel-config'), ['begin', 'usb_start'])

    def test_usb_first_bind_errors_do_not_start_an_indefinite_wait(self):
        self.assertEqual(self.case('usb-first-bind-error'), ['begin'])
        self.assertEqual(self.case('usb-first-accessory-error'), ['begin', 'usb_start'])

    def test_peer_shutdown_preserves_unread_bytes(self):
        self.assertEqual(self.case('peer'), ['begin'])


if __name__ == '__main__':
    unittest.main()
