#pragma once

#include <chrono>
#include <cstdint>
#include <x86intrin.h>  // __rdtsc, __rdtscp, _mm_lfence

namespace etf::timing {

// Hot-path timestamp. 
// Unordered: may execute a few dozen cycles early/late
inline std::uint64_t rdtsc() noexcept { 
    return __rdtsc(); 
}

// Start of a measured region
inline std::uint64_t rdtsc_start() noexcept {
    // lfence: wait for all earlier instructions
    _mm_lfence();
    return __rdtsc();
}

// End of a measured region
// rdtscp waits for earlier instructions; the trailing
// lfence stops later instructions from starting before the read.
// *cpu receives IA32_TSC_AUX (Linux: cpu | node << 12) -> detect migration 
// (2nd return value through pointer)
inline std::uint64_t rdtsc_end(std::uint32_t* cpu = nullptr) noexcept {
    unsigned int aux;
    // rdtscp waits for earlier instructions
    const std::uint64_t t = __rdtscp(&aux);
    _mm_lfence(); // block later instructions from starting before the read

    // extract CPU from IA32_TSC_AUX (Linux: cpu | node << 12)
    if (cpu) *cpu = aux & 0xFFFu;
    return t;
}

std::uint64_t mono_ns() noexcept;  // CLOCK_MONOTONIC in ns (vDSO, no syscall)

// A TSC reading and a CLOCK_MONOTONIC reading taken at (nearly) the same instant.
struct TscMonoPair {
    std::uint64_t tsc;
    std::uint64_t ns;
};

// Best of 16 bracketed reads (tightest bracket wins, TSC = bracket midpoint).
// Robust against a slow first read (cold caches after sleep) or an interrupt.
TscMonoPair sample_pair() noexcept;

class TscClock {
public:
    // Read TSC and CLOCK_MONOTONIC at two instants, sleep for a while, 
    // read again, and compute ns/tick.
    // only way to create a TscClock
    static TscClock calibrate(std::chrono::milliseconds window = std::chrono::milliseconds{200});

    double ghz() const noexcept { 
        return ns_per_tick_ > 0 ? 1.0 / ns_per_tick_ : 0.0;
    }

    std::int64_t ticks_to_ns(std::uint64_t ticks) const noexcept {
        return static_cast<std::int64_t>(static_cast<double>(ticks) * ns_per_tick_);
    }

    double ns_per_tick() const noexcept { 
        return ns_per_tick_; 
    }
private:
    // private constructor
    explicit TscClock(double ns_per_tick) noexcept : ns_per_tick_{ns_per_tick} {}
    double ns_per_tick_{};
};

} // namespace etf::timing
