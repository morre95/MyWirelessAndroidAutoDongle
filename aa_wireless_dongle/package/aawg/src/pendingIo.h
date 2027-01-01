#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>

// One forwarding thread publishes progress, the client thread samples it.
// An idle read has no timestamp until a TCP frame has actually started.
class PendingIo {
public:
    explicit PendingIo(bool enabled = false) : enabled(enabled) {}

    struct ClearOnReturn {
        PendingIo& io;
        ~ClearOnReturn() {
            if (io.enabled) io.since.store(0, std::memory_order_relaxed);
        }
    };

    void progress() {
        if (enabled) since.store(now(), std::memory_order_relaxed);
    }

    // One warning per blocked operation. Unsigned subtraction tolerates
    // wraparound of the millisecond tick on 32-bit boards.
    std::optional<uint32_t> stalledFor(uint32_t thresholdMs = 3000) {
        const auto start = since.load(std::memory_order_relaxed);
        if (!start || start == reported) return std::nullopt;
        const uint32_t age = now() - start;
        if (age < thresholdMs) return std::nullopt;
        reported = start;
        return age;
    }

private:
    static uint32_t now() {
        const auto t = std::chrono::steady_clock::now().time_since_epoch();
        const auto ms = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(t).count());
        return ms ? ms : 1;
    }

    const bool enabled;
    std::atomic<uint32_t> since{0};
    uint32_t reported = 0;
};
