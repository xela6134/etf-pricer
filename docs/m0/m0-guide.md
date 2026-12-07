# M0 — Build skeleton + TSC timing helper

**Goal:** a CMake + Ninja project that builds cleanly with GCC and Clang (with `-Werror`), has sanitizer builds,
and a calibrated TSC timing helper with a benchmark. Everything later (latency histograms in M2/M8) uses this.

**Rule:** you write the code. Send me each piece for review as you finish it — **start with the CMake files.**

---

## Overview

| Step | File(s) | What you produce | Review? |
|---|---|---|---|
| 1 | `CMakeLists.txt`, `CMakePresets.json`, `.gitignore` | Build system with warnings, sanitizers, GCC/Clang presets | **Yes — send first** |
| 2 | (system setting) | `perf` hardware counters enabled | No — just run the commands |
| 3 | `include/etf/timing.hpp`, `src/timing.cpp` | `rdtsc` wrappers + `TscClock` calibration | Yes |
| 4 | `bench/timing_bench.cpp` | Prints overhead of each clock + calibration check | Yes |
| 5 | `scripts/bench_setup.sh` | Script to put the laptop in "benchmark mode" and back | Yes (quick) |
| 6 | — | Answer the M0 check questions | — |

---

## Step 1 — CMake

### What to do
- [x] `CMakeLists.txt`:
  - [ ] `cmake_minimum_required(VERSION 3.28)`, `project(etf_pricer CXX)`
  - [ ] `CMAKE_CXX_STANDARD 17`, `CMAKE_CXX_STANDARD_REQUIRED ON`, `CMAKE_CXX_EXTENSIONS OFF` (gives `-std=c++17`, not `-std=gnu++17`)
  - [ ] `CMAKE_EXPORT_COMPILE_COMMANDS ON` (for clangd / clang-tidy)
  - [ ] An `INTERFACE` library `etf_warnings` carrying `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`
  - [ ] A cache option `ETF_SANITIZER` with values `none` (default), `asan`, `tsan`
    - `asan` → `-fsanitize=address,undefined -fno-omit-frame-pointer` (compile **and** link flags)
    - `tsan` → `-fsanitize=thread` (compile and link)
  - [ ] Release flags: `-O2 -march=native`. RelWithDebInfo: `-O2 -g -march=native` (+ `-fno-omit-frame-pointer` helps `perf`)
  - [ ] Static library `etf_core` from `src/timing.cpp`, public include dir `include/`
  - [ ] Executable `timing_bench` from `bench/timing_bench.cpp`, links `etf_core`
  - [ ] Both targets link `etf_warnings`
- [x] `CMakePresets.json` with generator `Ninja`, `binaryDir` = `${sourceDir}/build/${presetName}`, presets:
  `gcc-debug`, `gcc-release`, `gcc-relwithdebinfo`, `gcc-asan`, `gcc-tsan`, `clang-release`
  (set `CMAKE_CXX_COMPILER` to `g++` / `clang++` in each)
- [ ] Add `build/` to `.gitignore`

### Why it's done this way
- **Warnings on a target, not globally:** later we pull in GoogleTest; its code won't survive *our* `-Werror`.
- **Sanitizer as an option, not a build type:** ASan and TSan can't be combined in one binary, so they're separate builds anyway; an option is simpler than custom build types.
- **`-march=native`:** fine locally; production builds use a fixed `-march` because binaries run on a whole fleet of machines.

### How to check
```bash
cmake --preset gcc-release && cmake --build build/gcc-release
cmake --preset clang-release && cmake --build build/clang-release
cmake --preset gcc-asan && cmake --build build/gcc-asan
cmake --preset gcc-tsan && cmake --build build/gcc-tsan     # run tsan binaries with `setarch -R` (see machine-notes M0)
```
(Empty `.cpp` files will compile; `timing_bench` needs at least an empty `main`.)

---

## Step 2 — Enable perf hardware counters

Ubuntu blocks them by default (`perf_event_paranoid = 4`). Run once:
```bash
echo 'kernel.perf_event_paranoid = 1' | sudo tee /etc/sysctl.d/99-perf.conf
sudo sysctl --system
perf stat -e cycles,instructions true     # should print real numbers, not "<not supported>"
```
Note: this CPU has two PMUs, so events appear as `cpu_core/cycles/` (P-cores) and `cpu_atom/cycles/` (E-cores).

---

## Step 3 — Timing helper (`include/etf/timing.hpp`, `src/timing.cpp`)

### Concepts (read before coding)
| Instruction | What it does | Use it for |
|---|---|---|
| `rdtsc` | Reads the timestamp counter. **Not ordered**: the CPU may run it before earlier instructions finish or after later ones start. | Hot-path timestamps (M8). Error is only tens of cycles. |
| `lfence; rdtsc` | `lfence` makes earlier instructions finish first. | **Start** of a benchmark region |
| `rdtscp; lfence` | `rdtscp` waits for earlier instructions; `lfence` stops later ones starting early. Also returns `aux` = CPU number. | **End** of a benchmark region |
| `clock_gettime(CLOCK_MONOTONIC)` | vDSO call (no syscall), ~20 ns, returns ns. | Reference clock for calibration; fallback |

- **The TSC measures wall time, not CPU cycles.** It ticks at a fixed rate regardless of turbo/power state ("invariant TSC"). Use `perf stat` if you want real cycles.
- **Calibration:** read `(tsc, mono_ns)` at the start, sleep ~200 ms, read again. `ns_per_tick = Δns / Δtsc`. Take each pair of reads back-to-back so they describe the same instant.
- **`aux` from `rdtscp`:** on Linux = `cpu | (node << 12)`. If the CPU at start ≠ CPU at end, the thread migrated → discard that sample.
- Intrinsics: `#include <x86intrin.h>` → `__rdtsc()`, `__rdtscp(&aux)`, `_mm_lfence()`.
- Optional reading: Intel whitepaper *"How to Benchmark Code Execution Times on Intel IA-32 and IA-64"*, sections 3.1–3.2 only.

### What to do
- [ ] Implement this interface (bodies are yours):
```cpp
#pragma once
#include <chrono>
#include <cstdint>

namespace etf::timing {

inline std::uint64_t rdtsc() noexcept;                                  // hot-path timestamp
inline std::uint64_t rdtsc_start() noexcept;                            // lfence; rdtsc
inline std::uint64_t rdtsc_end(std::uint32_t* cpu = nullptr) noexcept;  // rdtscp; lfence
std::uint64_t mono_ns() noexcept;                                       // CLOCK_MONOTONIC in ns

class TscClock {
public:
    static TscClock calibrate(std::chrono::milliseconds window = std::chrono::milliseconds{200});
    double ghz() const noexcept;
    std::int64_t ticks_to_ns(std::uint64_t ticks) const noexcept;
private:
    double ns_per_tick_{};
};

} // namespace etf::timing
```
- [ ] Inline functions go in the header (they must inline into hot loops); `mono_ns` and `calibrate` go in `src/timing.cpp`.

---

## Step 4 — Benchmark (`bench/timing_bench.cpp`)

> Learning doc with file roles, plan and syntax primer: **`docs/m0-step4.md`**

### What to do
- [ ] Pin the process to **CPU 4** (`sched_setaffinity`, or run with `taskset -c 4`)
- [ ] Calibrate and print the TSC frequency in GHz
- [ ] Measure the cost per call (~10M calls each) of: `rdtsc`, `lfence+rdtsc`, `rdtscp`, `clock_gettime(CLOCK_MONOTONIC)`. Print a table in ns/call.
- [ ] Drift check: run 5 s, compare elapsed time from `TscClock::ticks_to_ns` vs `mono_ns()`; print the difference in ppm
- [ ] Make sure the compiler can't delete the measured loop (e.g. accumulate the results into a value you print, or use a `volatile` sink)

### Getting started (skeleton: fill in the TODOs)
Build it in this order, and compile and run after each part:

- [x] **4a. Calibrate and print.** Smallest useful program. Check the GHz against `journalctl -k | grep -i tsc` (2918.4 MHz).
- [x] **4b. Pin to CPU 4.** Confirm with `rdtsc_end(&cpu)` that you're really on CPU 4.
- [x] **4c. Overhead of one clock** (`rdtsc`), then generalise to all four.
- [x] **4d. Drift check.** (Claude wrote it)

```cpp
#include "etf/timing.hpp"
#include <sched.h>     // sched_setaffinity, cpu_set_t, CPU_ZERO, CPU_SET
#include <cstdio>
#include <thread>

using namespace etf::timing;

namespace {

void pin_to(int cpu) {
    // TODO: cpu_set_t set; CPU_ZERO(&set); CPU_SET(cpu, &set);
    //       sched_setaffinity(0 /* = this thread */, sizeof(set), &set); check the return value (!= 0 → perror + exit)
}

volatile std::uint64_t g_sink;   // writes to a volatile can't be optimised away

// Cost of one call of f(), in ns. f is any callable returning uint64_t (a lambda).
template <class F>
double ns_per_call(const TscClock& clk, F f) {
    constexpr int kIters = 10'000'000;
    std::uint64_t acc = 0;
    // TODO: warm-up loop (~100k calls, add results to acc)
    // TODO: t0 = rdtsc_start(); loop kIters times: acc += f(); t1 = rdtsc_end();
    // TODO: g_sink = acc;   ← why? see "Hints"
    // TODO: return ticks_to_ns(t1 - t0) / kIters   (careful: int64 / int → integer division!)
}

} // namespace

int main() {
    // TODO 4b: pin_to(4)
    // TODO 4a: auto clk = TscClock::calibrate(); print clk.ghz()
    // TODO 4c: print a row per clock:
    //   ns_per_call(clk, [] { return rdtsc(); })
    //   ... rdtsc_start(), rdtsc_end(), mono_ns()
    // TODO 4d: (ns0, tsc0) → sleep 5 s → (ns1, tsc1);
    //          ppm = (ticks_to_ns(tsc1 - tsc0) - (ns1 - ns0)) / (ns1 - ns0) * 1e6
}
```

### Hints / concepts
- **Why a template + lambda for `ns_per_call`?** Each lambda has its own type, so the template is instantiated once per
  clock, and `f()` inlines straight into the loop. A function pointer would add an indirect call (~1–2 ns) to every
  measurement and distort a 8 ns result. This is your first taste of "templates for zero-cost abstraction" (later: CRTP).
- **Why the sink?** If `acc` is never used, `-O2` may delete the computation. `rdtsc` itself survives (it's volatile asm), but
  get into the habit: *every benchmark result must be observable*. You can check by looking at the asm:
  `objdump -d --no-show-raw-insn build/gcc-release/timing_bench | less` and search for `rdtsc`.
- **Why time the whole loop, not each call?** One measurement of ~8 ns with ~8–14 ns of measurement overhead is
  mostly noise. 10M calls between two timestamps averages that overhead away.
- **`-Wconversion` will complain** about `int64 → double` and `uint64 → double`. Use explicit `static_cast<double>`.
- **Drift check:** for the 5 s run use plain `mono_ns()` and `rdtsc_start()` at both ends. Expect |ppm| < 1.

### Gotchas (specific to your `timing.hpp`)
- **Precision in `ns_per_call`:** `ticks_to_ns()` returns `int64_t`, which is fine for 10M calls (tens of ms → the
  truncation is < 1 ns out of ~10⁸). But simpler and exact: `static_cast<double>(t1 - t0) * clk.ns_per_tick() / kIters`.
  You added `ns_per_tick()` — use it.
- **`rdtsc_end` in a lambda:** `[] { return rdtsc_end(); }` works because of the default argument. Passing the
  function name directly (`ns_per_call(clk, rdtsc_end)`) does **not** — default args aren't part of the function type.
  Another reason to always wrap in a lambda.
- **Unsigned subtraction in the drift check:** `ns1 - ns0` is fine (always positive), but
  `ticks_to_ns(...) - (ns1 - ns0)` mixes `int64_t` and `uint64_t` → the signed side converts to unsigned, and a
  negative drift wraps to ~1.8e19. `-Wconversion`/`-Wsign-conversion` may not catch it. Convert both to `double`
  (or `int64_t`) **before** subtracting.
- **Read pairs back-to-back:** `tsc0 = rdtsc_start(); ns0 = mono_ns();` with nothing in between — same reason as in calibration.
- **Sleep:** `std::this_thread::sleep_for(std::chrono::seconds{5});` (`<thread>` is already in the skeleton).
- **Printing:** `std::printf("%-14s %6.2f ns\n", "rdtsc", x);` gives an aligned table without `<iostream>`.
- **Check the pin worked:** `std::uint32_t cpu; rdtsc_end(&cpu);` → expect `4`. Also `taskset -cp <pid>` from another shell.
- **What to expect** (rough, this CPU): `rdtsc` ~5–8 ns, `lfence+rdtsc` ~10–15 ns, `rdtscp+lfence` ~10–15 ns,
  `clock_gettime` ~15–25 ns. If `rdtsc` shows < 1 ns, the loop was optimised/overlapped badly — look at the asm.
  Think about *why* plain `rdtsc` in a tight loop measures throughput, not latency (they overlap since it isn't ordered).

### How to check
- Compare your GHz with what the kernel measured: `sudo dmesg | grep -i tsc` (or `journalctl -k | grep -i tsc`). They should match closely.
- Run it a few times, with and without `bench_setup.sh on` (Step 5), and note how much the numbers vary.

---

## Step 5 — `scripts/bench_setup.sh`

### What to do
- [x] `bench_setup.sh on`: (Claude wrote the script 2026-12-07; usage: `scripts/bench_setup.sh on [--no-turbo] | off | status`)
  - check AC power (`cat /sys/class/power_supply/*/online` → `1`), warn if on battery
  - set EPP to `performance` on all CPUs
  - optional flag to disable turbo (`/sys/devices/system/cpu/intel_pstate/no_turbo` → `1`)
- [ ] `bench_setup.sh off`: restore EPP `balance_performance`, turbo on
- [ ] Both modes print the current state (EPP, turbo, AC) so you can paste it next to benchmark results
- Exact commands are in `docs/machine-notes.md` → M0 section.

---

## Done when
- [ ] GCC and Clang release builds are clean with `-Werror`
- [ ] ASan and TSan presets build and `timing_bench` runs under them
- [ ] `timing_bench` prints the overhead table, and calibrated GHz ≈ kernel's TSC frequency
- [ ] `perf stat -e cycles,instructions ./build/gcc-release/timing_bench` shows real counters
- [ ] Check questions answered (I'll ask them after review)
