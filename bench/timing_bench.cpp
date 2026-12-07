#include "etf/timing.hpp"

#include <sched.h>     // sched_setaffinity, cpu_set_t, CPU_ZERO, CPU_SET
#include <cstdio>      // std::printf, std::perror
#include <cstdlib>     // std::exit
#include <thread>

using namespace etf::timing;

namespace {

// Pin this thread to a specific CPU using sched_setaffinity.
void pin_to(int cpu) {
    // TODO 4b: cpu_set_t set; CPU_ZERO(&set); CPU_SET(cpu, &set);
    //          sched_setaffinity(0 /* = this thread */, sizeof(set), &set); check the return value (!= 0 -> perror + exit)
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        std::perror("sched_setaffinity");
        std::exit(EXIT_FAILURE);
    }
}

[[maybe_unused]] volatile std::uint64_t g_sink;   // writes to a volatile can't be optimised away (drop [[maybe_unused]] once 4c uses it)

// Cost of one call of f(), in ns. f is any callable returning uint64_t (a lambda).
template <class F>
double ns_per_call(const TscClock& clk, F f) {
    // TODO 4c: constexpr int kIters = 10'000'000;  std::uint64_t acc = 0;
    // TODO 4c: warm-up loop (~100k calls, add results to acc)
    // TODO 4c: t0 = rdtsc_start(); loop kIters times: acc += f(); t1 = rdtsc_end();
    // TODO 4c: g_sink = acc;
    // TODO 4c: return the ns per call (as double)
    (void)clk; (void)f;   // remove once implemented (stops -Werror=unused-parameter)
    return 0.0;
}

} // namespace

int main() {
    // TODO 4b: pin_to(4) first, then confirm with rdtsc_end(&cpu) that you're on CPU 4
    pin_to(4);
    std::uint32_t cpu;
    rdtsc_end(&cpu);

    if (cpu != 4) {
        std::fprintf(stderr, "Failed to pin to CPU 4, is running on CPU %d\n", cpu);
        std::exit(EXIT_FAILURE);
    }

    std::printf("Pinned to CPU %d\n", cpu);

    // TODO 4a: calibrate a TscClock and print clk.ghz()   (expect ~2.9184, see docs/m0-step4.md)
    const auto clk = TscClock::calibrate();
    std::printf("TSC: %.4f GHz (%.6f ns/tick)\n", clk.ghz(), clk.ns_per_tick());

    // TODO 4c: print a row per clock:
    //   ns_per_call(clk, [] { return rdtsc(); })
    //   ... rdtsc_start(), rdtsc_end(), mono_ns()

    // TODO 4d: (tsc0, ns0) -> sleep 5 s -> (tsc1, ns1);
    //          ppm = (ticks_to_ns(tsc1 - tsc0) - (ns1 - ns0)) / (ns1 - ns0) * 1e6   (in double!)
    return 0;
}
