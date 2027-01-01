#include <cassert>
#include <cstdarg>
#include <string>
#include <vector>
#include "connection.h"
#include "statusLed.h"

static std::vector<std::string> lines;
Logger::Logger() {}
Logger::~Logger() {}
Logger* Logger::instance() {
    static Logger logger;
    return &logger;
}
void Logger::info(const char* fmt, ...) {
    char buffer[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    lines.emplace_back(buffer);
}

int main() {
    Connection log;
    using Light = Connection::Light;
    using Step = Connection::Step;
    for (unsigned tick = 0; tick < 40; ++tick) {
        assert(StatusLed::on(Light::Phone, tick) == (tick % 20 == 0 || tick % 20 == 3));
        assert(StatusLed::on(Light::Car, tick) == (tick % 20 < 10));
        assert(StatusLed::on(Light::Active, tick));
        assert(StatusLed::on(Light::Error, tick) == (tick % 4 < 2));
    }
    assert(!StatusLed::validName(""));
    assert(!StatusLed::validName("../status"));
    assert(!StatusLed::validName(".."));
    assert(StatusLed::validName("board:green:status"));
    for (auto mode : {ConnectionStrategy::PHONE_FIRST, ConnectionStrategy::USB_FIRST,
                      ConnectionStrategy::DONGLE_MODE}) {
        log.begin(mode);
        const auto attempt = log.stamp().id;
        assert(attempt > 0);
        if (mode == ConnectionStrategy::USB_FIRST) {
            assert(log.light() == Light::Car);
            log.event(Step::AccessoryStart);
        }
        assert(log.light() == Light::Phone);
        log.event(Step::Bluetooth, attempt);
        log.event(Step::WifiRejected, attempt, -3);
        assert(log.light() == Light::Error);
        log.event(Step::Bluetooth, attempt);
        assert(log.light() == Light::Phone);
        log.event(Step::Tcp);
        assert(log.light() == Light::Car);
        log.event(Step::WifiTruncated, attempt);
        assert(lines.back().find("step=wifi_closed_after_tcp") != std::string::npos);
        log.event(Step::AccessoryOpen);
        log.event(Step::ToCar);
        log.event(Step::ToCar);
        assert(log.light() != Light::Active);
        log.event(Step::ToPhone);
        assert(log.light() == Light::Active);
        log.event(Step::WifiTimeout, attempt);
        assert(log.light() == Light::Active);
        log.event(Step::Stopped);
        assert(log.light() == Light::Error);
        const auto count = lines.size();
        log.event(Step::WifiUnknown, attempt);
        assert(lines.size() == count);
    }
    log.begin(ConnectionStrategy::PHONE_FIRST);
    for (const auto step : {Step::UsbStartTimeout, Step::UsbRetry, Step::AccessoryConfigured,
                            Step::UsbConfigTimeout, Step::UsbDisconnected}) {
        log.event(step, 3);  // late event from the previous attempt
        assert(lines.back().find("step=begin") != std::string::npos);
    }
    log.event(Step::AccessoryConfigured);
    assert(lines.back().find("step=usb_configured") != std::string::npos);
    log.event(Step::UsbConfigTimeout);
    assert(lines.back().find("step=usb_config_timeout") != std::string::npos);
    log.event(Step::UsbRetry);
    assert(lines.back().find("step=usb_retry") != std::string::npos);
    log.event(Step::UsbStartTimeout);
    assert(lines.back().find("step=usb_start_timeout") != std::string::npos);
    log.event(Step::UsbDisconnected);
    assert(lines.back().find("step=usb_disconnected") != std::string::npos);
    log.event(Step::Stopped);
    assert(lines.front().find("attempt=1 elapsed_ms=") != std::string::npos);
    assert(lines.back().find("attempt=4 ") != std::string::npos);
    assert(lines.back().find("step=stopped") != std::string::npos);
    puts("Connection timeline tests passed");
}
