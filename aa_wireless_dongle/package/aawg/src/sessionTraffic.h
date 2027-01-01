#pragma once

#include <atomic>
#include <chrono>
#include <optional>

// One instance per accepted session. The workers only signal successful
// writes. The control thread owns all timers and decides when to remember
// the phone. Traffic samples are deliberately independent of diagnostic logs.
class SessionTraffic {
public:
    using Clock = std::chrono::steady_clock;
    void toPhone() { phone.store(true, std::memory_order_relaxed); }
    void toCar() { car.store(true, std::memory_order_relaxed); }

    bool sample(Clock::time_point now = Clock::now()) {
        if (confirmed) return false;
        const auto stale = [now](const auto& last) {
            return last && now - *last >= std::chrono::seconds(10);
        };
        if (stale(lastPhone) || stale(lastCar)) {
            since.reset();
            if (stale(lastPhone)) lastPhone.reset();
            if (stale(lastCar)) lastCar.reset();
        }
        if (phone.exchange(false, std::memory_order_relaxed)) lastPhone = now;
        if (car.exchange(false, std::memory_order_relaxed)) lastCar = now;
        if (!lastPhone || !lastCar) return false;
        if (!since) since = now;
        const auto deadline = *since + std::chrono::seconds(60);
        confirmed = *lastPhone >= deadline && *lastCar >= deadline;
        return confirmed;
    }

private:
    std::atomic<bool> phone{false}, car{false};
    std::optional<Clock::time_point> lastPhone, lastCar, since;
    bool confirmed = false;
};
