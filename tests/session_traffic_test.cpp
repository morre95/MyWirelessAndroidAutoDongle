#include <cassert>
#include <chrono>
#include <cstdio>
#include "sessionTraffic.h"

using namespace std::chrono_literals;

int main() {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::time_point{};
    SessionTraffic session;
    // A single burst, a long one-way stream and a silent link never qualify.
    session.toPhone();
    session.toCar();
    for (int i = 0; i < 80; ++i) {
        session.toPhone();
        assert(!session.sample(start + i * 1s));
    }
    for (int i = 80; i < 160; ++i) {
        if (i % 5 == 0) session.toPhone();
        if (i % 2 == 0) session.toCar();
        assert(session.sample(start + i * 1s) == (i == 140));
    }
    // A new connection cannot inherit any of the previous qualification.
    SessionTraffic next;
    for (int i = 0; i <= 130; ++i) {
        next.toCar();
        if (i < 59 || i >= 70) next.toPhone();
        assert(next.sample(start + i * 1s) == (i == 130));
    }
    SessionTraffic paused;
    paused.toPhone();
    paused.toCar();
    assert(!paused.sample(start));
    paused.toPhone();
    paused.toCar();
    assert(!paused.sample(start + 65s));
    puts("Sustained two-way traffic tests passed");
}
