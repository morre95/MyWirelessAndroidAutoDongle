#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include "uevent.h"

class UsbManager {
public:
    static UsbManager& instance();

    void init();
    bool enableDefaultAndWaitForAccessory(std::chrono::milliseconds timeout = std::chrono::milliseconds(0),
                                          int phoneFd = -1);
    void disableGadget();

private:
    UsbManager();
    UsbManager(UsbManager const&) = delete;
    UsbManager& operator=(UsbManager const&) = delete;

    int writeGadgetFile(std::string gadgetName, std::string relativeFilePath, const char* content);
    bool enableGadget(std::string name);
    bool disableGadget(std::string name);

    enum class Phase { Idle, WaitStart, Started, WaitConfig, Configured, Disconnected };
    void arm(Phase next);
    void onUevent(const UeventEnv& env);
    bool wait(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds timeout, int phoneFd);

    static std::string s_udcName;
    std::mutex mutex;
    std::condition_variable changed;
    Phase phase = Phase::Idle;
    unsigned attempt = 0;
    unsigned long long sequence = 0;
};
