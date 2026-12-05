#pragma once
#include <chrono>
#include <cstdint>
#include <x86intrin.h>  // __rdtsc, __rdtscp, _mm_lfence

namespace etf::timing {

// Hot-path timestamp. Unordered: may execute a few dozen cycles early/late.
inline std::uint64_t rdtsc() noexcept { return __rdtsc(); }

// Start of a measured region: lfence waits for all earlier instructions to finish
// before the TSC is read.
inline std::uint64_t rdtsc_start() noexcept
{
    _mm_lfence();
    return __rdtsc();
}

// End of a measured region: rdtscp waits for earlier instructions; the trailing
// lfence stops later instructions starting before the read.
// *cpu receives IA32_TSC_AUX (Linux: cpu | node << 12) -> detect migration.
inline std::uint64_t rdtsc_end(std::uint32_t* cpu = nullptr) noexcept
{
    unsigned int aux;
    const std::uint64_t t = __rdtscp(&aux);
    _mm_lfence();
    if (cpu) *cpu = aux & 0xFFFu;
    return t;
}

std::uint64_t mono_ns() noexcept;  // CLOCK_MONOTONIC in ns (vDSO, no syscall)

class TscClock {
public:
    static TscClock calibrate(std::chrono::milliseconds window = std::chrono::milliseconds{200});
    double ghz() const noexcept { return ns_per_tick_ > 0 ? 1.0 / ns_per_tick_ : 0.0; }
    std::int64_t ticks_to_ns(std::uint64_t ticks) const noexcept
    {
        return static_cast<std::int64_t>(static_cast<double>(ticks) * ns_per_tick_);
    }
    double ns_per_tick() const noexcept { return ns_per_tick_; }

private:
    explicit TscClock(double ns_per_tick) noexcept : ns_per_tick_{ns_per_tick} {}
    double ns_per_tick_{};
};

} // namespace etf::timing
