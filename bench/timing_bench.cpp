#include "etf/timing.hpp"

#include <sched.h>     // sched_setaffinity, cpu_set_t, CPU_ZERO, CPU_SET
#include <cstdio>      // std::printf, std::perror
#include <cstdlib>     // std::exit
#include <chrono>      // std::chrono::seconds
#include <thread>      // std::this_thread::sleep_for

using namespace etf::timing;

constexpr int kCpu = 4;
constexpr int kIters = 10'000'000;

namespace {

// Pin this thread to a specific CPU using sched_setaffinity.
void pin_to(int cpu) {
    // TODO 4b: cpu_set_t set; CPU_ZERO(&set); CPU_SET(cpu, &set);
    //          sched_setaffinity(0 /* = this thread */, sizeof(set), &set); check the return value (!= 0 -> perror + exit)
    cpu_set_t set;
    CPU_ZERO(&set);     // clear every bit
    CPU_SET(cpu, &set); // allow CPU 2
    if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        std::perror("sched_setaffinity");
        std::exit(EXIT_FAILURE);
    }
}

volatile std::uint64_t g_sink;   // writes to a volatile can't be optimised away

// Cost of one call of f(), in ns. f is any callable returning uint64_t (a lambda).
template <class F>
double ns_per_call(const TscClock& clk, F f) {
    std::uint64_t acc = 0;

    // Need a warm up loop to avoid measuring cold cache misses, etc
    for (int i = 0; i < 100'000; ++i) {
        acc += f();
    }

    const std::uint64_t t0 = rdtsc_start();
    for (int i = 0; i < kIters; ++i) {
        acc += f();
    }
    const std::uint64_t t1 = rdtsc_end();
    g_sink = acc;

    // returns nanoseconds per call
    // (ticks) * (nanoseconds/tick) / (iterations)
    return static_cast<double>(t1 - t0) * clk.ns_per_tick() / kIters;
}

} // namespace

int main() {
    // pin to core 4 (kCpu)
    pin_to(kCpu);
    std::uint32_t cpu = 0; // good to write =0 just in case rdtsc_end breaks
    rdtsc_end(&cpu);

    if (cpu != kCpu) {
        std::fprintf(stderr, "Failed to pin to CPU %d, is running on CPU %u\n", kCpu, cpu);
        std::exit(EXIT_FAILURE);
    }

    std::printf("Pinned to CPU %u\n", cpu);

    const auto clk = TscClock::calibrate();
    std::printf("TSC: %.4f GHz (%.4f ns/tick)\n", clk.ghz(), clk.ns_per_tick());

    std::printf("ns per call:\n");
    std::printf("rdtsc: %.4f ns\n", ns_per_call(clk, [] { return rdtsc(); }));
    std::printf("rdtsc_start: %.4f ns\n", ns_per_call(clk, [] { return rdtsc_start(); }));
    std::printf("rdtsc_end: %.4f ns\n", ns_per_call(clk, [] { return rdtsc_end(); }));
    std::printf("mono_ns: %.4f ns\n", ns_per_call(clk, [] { return mono_ns(); }));
    
    // 4d: drift check.
    // Check if TSC and CLOCK_MONOTONIC agree on how much time passed over 5 s.
    constexpr auto kDriftWindow = std::chrono::seconds{5};

    // Read each pair the same way calibrate() does (best of 16, bracket midpoint),
    // so both ends have the same tiny error and it cancels.
    const TscMonoPair p0 = sample_pair();

    // Sleeping here goes into a deep idle state
    // The first clock_gettime is a bit delayed because caches are cold
    // (reason why HFTs use busy poll and not sleeping)
    std::this_thread::sleep_for(kDriftWindow);

    // A single read here would be ~1 µs late (first read after wake-up),
    // which showed up as a fake -0.2 ppm drift. sample_pair() discards the slow read.
    const TscMonoPair p1 = sample_pair();

    // Elapsed time according to each clock. 
    // Convert to double *before* subtracting them from each other:
    // tsc_elapsed - mono_elapsed can be negative, and in unsigned maths it would wrap to ~1.8e19.
    const double tsc_elapsed_ns  = static_cast<double>(clk.ticks_to_ns(p1.tsc - p0.tsc));
    const double mono_elapsed_ns = static_cast<double>(p1.ns - p0.ns);

    // ppm = parts per million: (error / true value) * 1'000'000. 1 ppm over 5 s = 5 µs.
    // anything over 10 ppm is pretty bad, calibrate() went wrong
    const double ppm = (tsc_elapsed_ns - mono_elapsed_ns) / mono_elapsed_ns * 1e6;

    std::printf("drift over %lld s: mono = %.0f ns, tsc = %.0f ns, diff = %+.3f ppm\n",
                static_cast<long long>(kDriftWindow.count()), mono_elapsed_ns, tsc_elapsed_ns, ppm);

    return 0;
}
