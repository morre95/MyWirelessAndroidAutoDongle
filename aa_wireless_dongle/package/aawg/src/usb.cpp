#include <dirent.h>
#include <string.h>
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <poll.h>

#include "common.h"
#include "connection.h"
#include "uevent.h"
#include "usb.h"

using namespace std::chrono_literals;
constexpr auto configTimeout = 5s;
constexpr auto retryTimeout = 10s;

constexpr const char* defaultGadgetName = "default";
constexpr const char* accessoryGadgetName = "accessory";

/*static*/ std::string UsbManager::s_udcName;

UsbManager& UsbManager::instance() {
    static UsbManager instance;
    return instance;
}

void UsbManager::init() {
    // Init does not actually do anything but provides an intuitive place to cause the constructor call earlier than first use.
}

UsbManager::UsbManager() {
    Logger::instance()->info("Initializing USB Manager\n");

    // One observer for the lifetime of the daemon. It never performs a
    // gadget switch, waits for the host, or keeps per-attempt callbacks.
    UeventMonitor::instance().addHandler([this](const UeventEnv& env) {
        onUevent(env);
        return false;
    });

    disableGadget();

    DIR* dirSysClassUdc = opendir("/sys/class/udc/");
    if (dirSysClassUdc == NULL) {
        Logger::instance()->info("USB Manager: Error opening /sys/class/udc/: %s\n", strerror(errno));
        return;
    }
    
    struct dirent* dirEntry = NULL;
    while ((dirEntry = readdir(dirSysClassUdc)) != NULL) {
        if (dirEntry->d_name[0] == '.') {
            continue;
        }

        s_udcName = dirEntry->d_name;
    }

    closedir(dirSysClassUdc);

    if (s_udcName.empty()) {
        Logger::instance()->info("USB Manager: Did not find a valid UDC to use\n");
    } else {
        Logger::instance()->info("USB Manager: Found UDC %s\n", s_udcName.c_str());
    }
}

int UsbManager::writeGadgetFile(std::string gadgetName, std::string relativeFilePath, const char* content) {
    std::string gadgetFilePath = "/sys/kernel/config/usb_gadget/" + gadgetName + "/" + relativeFilePath;
    FILE* gadgetFile = fopen(gadgetFilePath.c_str(), "w");
    if (gadgetFile == nullptr) {
        return errno;
    }

    // configfs applies the value on flush, so errors like EBUSY surface from fclose.
    const bool written = fputs(content, gadgetFile) >= 0 && fputc('\n', gadgetFile) != EOF;
    const int writeErrno = errno;
    if (fclose(gadgetFile) != 0) {
        return errno;
    }
    return written ? 0 : writeErrno;
}

bool UsbManager::enableGadget(std::string gadgetName) {
    if (int error = writeGadgetFile(gadgetName, "UDC", s_udcName.c_str()); error != 0) {
        Logger::instance()->info("USB Manager: Failed to enable gadget %s on UDC %s: %s\n", gadgetName.c_str(), s_udcName.c_str(), strerror(error));
        return false;
    }
    return true;
}

bool UsbManager::disableGadget(std::string gadgetName) {
    // ENODEV means the gadget was not bound to a UDC, i.e. it is already disabled.
    if (int error = writeGadgetFile(gadgetName, "UDC", ""); error != 0 && error != ENODEV) {
        Logger::instance()->info("USB Manager: Failed to disable gadget %s: %s\n", gadgetName.c_str(), strerror(error));
        return false;
    }
    return true;
}

void UsbManager::disableGadget() {
    std::lock_guard<std::mutex> lock(mutex);
    phase = Phase::Idle;
    changed.notify_all();
    disableGadget(defaultGadgetName);
    disableGadget(accessoryGadgetName);

    Logger::instance()->info("USB Manager: Disabled all USB gadgets\n");
}

void UsbManager::arm(Phase next) {
    // Drop uevents that were already queued when we began this binding.
    sequence = 0;
    std::ifstream("/sys/kernel/uevent_seqnum") >> sequence;
    phase = next;
}

void UsbManager::onUevent(const UeventEnv& env) {
    const auto matches = [&](const char* key, const char* value) {
        const auto it = env.find(key);
        return it != env.end() && it->second == value;
    };
    const bool start = matches("DEVNAME", "usb_accessory") && matches("ACCESSORY", "START");
    // S92usb_gadget creates accessory first (android0), then MTP (android1).
    // Both can emit CONFIGURED, and MTP normally disconnects during START.
    const bool accessory = matches("SUBSYSTEM", "android_usb") &&
                           matches("DEVPATH", "/devices/virtual/android_usb/android0");
    if (!start && !accessory) return;

    std::lock_guard<std::mutex> lock(mutex);
    if (phase == Phase::Idle) return;
    if (sequence) {
        const auto it = env.find("SEQNUM");
        if (it == env.end()) return;
        const auto& text = it->second;
        unsigned long long number = 0;
        const auto end = text.data() + text.size();
        const auto parse = std::from_chars(text.data(), end, number);
        if (parse.ec != std::errc{} || parse.ptr != end || number <= sequence) return;
    }

    using Step = Connection::Step;
    if (phase == Phase::WaitStart && start) {
        phase = Phase::Started;
        Connection::instance().event(Step::AccessoryStart, attempt);
    } else if (phase == Phase::WaitConfig && accessory && matches("USB_STATE", "CONFIGURED")) {
        phase = Phase::Configured;
        Connection::instance().event(Step::AccessoryConfigured, attempt);
    } else if ((phase == Phase::WaitConfig || phase == Phase::Configured) &&
               accessory && matches("USB_STATE", "DISCONNECTED")) {
        phase = Phase::Disconnected;
        Connection::instance().event(Step::UsbDisconnected, attempt);
    } else {
        return;
    }
    changed.notify_all();
}

// Returns true only on timeout. A cancelled wait goes idle, and the caller
// never treats cancellation or cable removal as a reason to retry.
bool UsbManager::wait(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds timeout, int phoneFd) {
    const auto waiting = phase;
    if (timeout == 0ms) {
        changed.wait(lock, [&] { return phase != waiting; });
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (phase == waiting) {
        const auto now = std::chrono::steady_clock::now();
        if (phoneFd >= 0) {
            // Never consume early phone data or spin when POLLIN is set.
            pollfd peer{phoneFd, POLLRDHUP, 0};
            if (poll(&peer, 1, 0) > 0 && peer.revents) {
                Logger::instance()->info("USB Manager: Phone disconnected while waiting for USB\n");
                phase = Phase::Idle;
                return false;
            }
        }
        if (now >= deadline) return true;
        changed.wait_until(lock, phoneFd < 0 ? deadline : std::min(deadline, now + 200ms));
    }
    return false;
}

bool UsbManager::enableDefaultAndWaitForAccessory(std::chrono::milliseconds timeout, int phoneFd) {
    const char* option = std::getenv("AAWG_USB_RETRY");
    const bool experimental = option && strcmp(option, "1") == 0;
    if (!experimental) phoneFd = -1;

    std::unique_lock<std::mutex> lock(mutex);
    attempt = Connection::instance().stamp().id;
    for (unsigned pass = 0; ; ++pass) {
        arm(Phase::WaitStart);
        if (!enableGadget(defaultGadgetName)) break;
        Logger::instance()->info("USB Manager: Enabled default gadget\n");
        if (wait(lock, pass ? retryTimeout : timeout, phoneFd)) {
            Connection::instance().event(Connection::Step::UsbStartTimeout, attempt);
        } else {
            if (phase != Phase::Started) break;
            Logger::instance()->info("USB Manager: Received accessory start request\n");
            if (!disableGadget(defaultGadgetName)) break;
            // Keep the existing disconnect interval, but allow cancellation.
            if (changed.wait_for(lock, 100ms, [&] { return phase == Phase::Idle; })) break;
            arm(Phase::WaitConfig);
            if (!enableGadget(accessoryGadgetName)) break;
            Logger::instance()->info("USB Manager: Switched to accessory gadget from default\n");
            if (!experimental) return true; // observe later CONFIGURED without delaying the proxy
            if (!wait(lock, configTimeout, phoneFd)) {
                if (phase == Phase::Configured) return true;
                break;
            }
            Connection::instance().event(Connection::Step::UsbConfigTimeout, attempt);
        }

        if (!experimental || pass != 0 || timeout == 0ms) break;
        Connection::instance().event(Connection::Step::UsbRetry, attempt);
        if (!disableGadget(defaultGadgetName) || !disableGadget(accessoryGadgetName)) break;
        phase = Phase::Started; // Ignore late events during the disconnect interval.
        if (changed.wait_for(lock, 100ms, [&] { return phase == Phase::Idle; })) break;
    }
    phase = Phase::Idle;
    return false;
}
