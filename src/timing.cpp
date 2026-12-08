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

// Read (tsc, ns) "at the same instant": bracket mono_ns() with two TSC reads,
// retry a few times and keep the tightest bracket (least likely to contain an
// interrupt or a slow cold-cache read). Use the midpoint of the bracket as the TSC value.
TscMonoPair sample_pair() noexcept {
    TscMonoPair best{};
    std::uint64_t best_width = ~0ull;
    for (int i = 0; i < 16; ++i) {
        const std::uint64_t t0 = rdtsc_start();
        const std::uint64_t ns = mono_ns();     // this takes around ~20ns, but sometimes way longer
        const std::uint64_t t1 = rdtsc_end();
        if (t1 - t0 < best_width) {
            best_width = t1 - t0;               // try keeping the narrowest bracket
            best = {t0 + (t1 - t0) / 2, ns};    // (least likely to contain an interrupt or a slow cold-cache read)
        }
    }
    return best;
}

TscClock TscClock::calibrate(std::chrono::milliseconds window) {
    const TscMonoPair a = sample_pair();    // (tsc, ns) pair
    std::this_thread::sleep_for(window);
    const TscMonoPair b = sample_pair();    // (tsc, ns) pair
    return TscClock{static_cast<double>(b.ns - a.ns) / static_cast<double>(b.tsc - a.tsc)};
}

} // namespace etf::timing
