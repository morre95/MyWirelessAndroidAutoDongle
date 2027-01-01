#pragma once

#include <chrono>
#include <mutex>
#include "common.h"

// One attempt spans the daemon loop, including any Bluetooth retries. D-Bus
// and uevent callbacks can outlive it, so they report with the captured ID.
class Connection {
public:
    enum class Light { Phone, Car, Active, Error };
    enum class Step {
        Bluetooth, WifiInfo, WifiStart, WifiConnected, WifiRejected, WifiUnknown,
        WifiMalformed, WifiTimeout, WifiTruncated, WifiIoError, Tcp, AccessoryStart,
        AccessoryConfigured, UsbStartTimeout, UsbConfigTimeout, UsbDisconnected,
        UsbRetry, AccessoryOpen, ToCar, ToPhone, Stopped
    };
    struct Stamp { unsigned id; long long ms; };
    static Connection& instance() {
        static Connection connection;
        return connection;
    }

    void begin(ConnectionStrategy mode) {
        std::lock_guard<std::mutex> guard(mutex);
        ++id;
        start = Clock::now();
        stopped = tcp = toCar = toPhone = false;
        state = mode == ConnectionStrategy::USB_FIRST ? Light::Car : Light::Phone;
        const auto bootMs = std::chrono::duration_cast<std::chrono::milliseconds>(start.time_since_epoch());
        Logger::instance()->info("Connection attempt=%u elapsed_ms=0 step=begin code=%d boot_ms=%lld\n",
                                 id, static_cast<int>(mode), static_cast<long long>(bootMs.count()));
    }

    void event(Step step, unsigned expected = 0, int code = 0) {
        std::lock_guard<std::mutex> guard(mutex);
        if (stopped || (expected && id != expected)) return;
        const char* name = "unknown";
        switch (step) {
            case Step::Bluetooth:
                if (!tcp) state = Light::Phone;
                name = "bluetooth";
                break;
            case Step::WifiInfo: name = "wifi_info_sent"; break;
            case Step::WifiStart: name = "wifi_start_ok"; break;
            case Step::WifiConnected: name = "wifi_connected"; break;
            case Step::WifiRejected: name = "wifi_rejected"; break;
            case Step::WifiUnknown: name = "wifi_unknown"; break;
            case Step::WifiMalformed: name = "wifi_malformed"; break;
            case Step::WifiTimeout: name = "wifi_timeout"; break;
            case Step::WifiTruncated:
                // The retry worker can close RFCOMM while a final status is
                // pending. After TCP, that close alone is no Wi-Fi failure.
                name = tcp ? "wifi_closed_after_tcp" : "wifi_truncated";
                break;
            case Step::WifiIoError: name = "wifi_io_error"; break;
            case Step::Tcp: tcp = true; state = Light::Car; name = "tcp_accepted"; break;
            case Step::AccessoryStart:
                if (!tcp) state = Light::Phone;
                name = "usb_start";
                break;
            case Step::AccessoryConfigured: name = "usb_configured"; break;
            case Step::UsbStartTimeout: name = "usb_start_timeout"; break;
            case Step::UsbConfigTimeout: name = "usb_config_timeout"; break;
            case Step::UsbDisconnected: name = "usb_disconnected"; break;
            case Step::UsbRetry: name = "usb_retry"; break;
            case Step::AccessoryOpen: name = "accessory_open"; break;
            case Step::ToPhone: toPhone = true; name = "first_usb_to_tcp"; break;
            case Step::ToCar: toCar = true; name = "first_tcp_to_usb"; break;
            case Step::Stopped: stopped = true; state = Light::Error; name = "stopped"; break;
        }
        // Late Bluetooth errors are advisory once the phone has connected.
        if (!tcp && (step == Step::WifiRejected || step == Step::WifiMalformed ||
                     step == Step::WifiTimeout || step == Step::WifiTruncated ||
                     step == Step::WifiIoError)) state = Light::Error;
        if (!stopped && toPhone && toCar) state = Light::Active;
        log(name, code);
    }

    Stamp stamp() const {
        std::lock_guard<std::mutex> guard(mutex);
        return {id, elapsed()};
    }

    Light light() const {
        std::lock_guard<std::mutex> guard(mutex);
        return state;
    }

private:
    using Clock = std::chrono::steady_clock;
    long long elapsed() const {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
    }
    void log(const char* name, int code) const {
        Logger::instance()->info("Connection attempt=%u elapsed_ms=%lld step=%s code=%d\n",
                                 id, elapsed(), name, code);
    }

    mutable std::mutex mutex;
    unsigned id = 0;
    Clock::time_point start = Clock::now();
    bool stopped = true, tcp = false, toPhone = false, toCar = false;
    Light state = Light::Phone;
};
