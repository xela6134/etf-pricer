#include "etf/timing.hpp"

#include <ctime>
#include <thread>

namespace etf::timing {

std::uint64_t mono_ns() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ull +
           static_cast<std::uint64_t>(ts.tv_nsec);
}

// separate namespace, only inside timing.cpp
// anonymous namespace for internal linkage for Pair and sample
// no other file can see this
namespace {
    struct Pair {
        std::uint64_t tsc;
        std::uint64_t ns;
    };

    // Read (tsc, ns) "at the same instant": bracket mono_ns() with two TSC reads,
    // retry a few times and keep the tightest bracket (least likely to contain an
    // interrupt). Use the midpoint of the bracket as the TSC value.
    Pair sample() noexcept {
        Pair best{};
        std::uint64_t best_width = ~0ull;
        for (int i = 0; i < 16; ++i) {
            const std::uint64_t t0 = rdtsc_start();
            const std::uint64_t ns = mono_ns();
            const std::uint64_t t1 = rdtsc_end();
            if (t1 - t0 < best_width) {
                best_width = t1 - t0;
                best = {t0 + (t1 - t0) / 2, ns};
            }
        }
        return best;
    }
} // namespace

TscClock TscClock::calibrate(std::chrono::milliseconds window) {
    const Pair a = sample();
    std::this_thread::sleep_for(window);
    const Pair b = sample();
    return TscClock{static_cast<double>(b.ns - a.ns) / static_cast<double>(b.tsc - a.tsc)};
}

} // namespace etf::timing
