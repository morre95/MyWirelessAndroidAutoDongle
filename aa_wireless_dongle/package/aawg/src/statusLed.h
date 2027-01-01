#pragma once

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <thread>
#include "connection.h"

// Opt in only on a board with a spare, untriggered LED. All sysfs I/O
// happens away from the forwarding threads.
class StatusLed {
public:
    using Light = Connection::Light;

    StatusLed() {
        const char* name = std::getenv("AAWG_STATUS_LED");
        if (!name || !*name) return;
        if (!validName(name)) {
            Logger::instance()->info("Invalid status LED name, ignoring\n");
            return;
        }
        try {
            worker = std::thread(&StatusLed::run, this, std::string("/sys/class/leds/") + name);
        } catch (const std::system_error&) {
            Logger::instance()->info("Cannot start status LED, continuing without it\n");
        }
    }

    ~StatusLed() {
        stop = true;
        if (worker.joinable()) worker.join();
    }

    static bool validName(const std::string& name) {
        return !name.empty() && name != "." && name != ".." && name.find('/') == std::string::npos;
    }

    static bool on(Light light, unsigned tick) {
        switch (light) {
            case Light::Phone: return tick % 20 == 0 || tick % 20 == 3;
            case Light::Car: return tick % 20 < 10;
            case Light::Active: return true;
            case Light::Error: return tick % 4 < 2;
        }
        return false;
    }

private:
    void run(std::string path) {
        Light last = Light::Phone;
        unsigned tick = 0;
        int previous = -1;
        while (!stop) {
            const Light state = Connection::instance().light();
            if (state != last) tick = 0;
            last = state;
            const int next = on(state, tick++);
            if (previous != next) {
                std::string triggers;
                std::ifstream trigger(path + "/trigger");
                if (trigger && (!std::getline(trigger, triggers) ||
                                triggers.find("[none]") == std::string::npos)) {
                    Logger::instance()->info("Status LED has a trigger, leaving it alone\n");
                    return;
                }
                std::ofstream brightness(path + "/brightness");
                if (!(brightness << next << std::endl)) {
                    Logger::instance()->info("Status LED unavailable, continuing without it\n");
                    return;
                }
                previous = next;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    std::atomic<bool> stop{false};
    std::thread worker;
};
