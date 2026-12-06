# M0 step 3: what was written and why

Code written for you (you were stuck): `include/etf/timing.hpp`, `src/timing.cpp`. Read them along with this file.

---

## 0. Big picture: why this file exists

**Goal of the whole project:** measure *tick-to-fair-value latency*. That's how long it takes from the simulator
sending a price to the pricer having an updated fair value. We expect a few µs, and we care about differences
of tens of ns. So we need a clock that is:

1. **Very cheap to read.** The clock must not distort what it's measuring.
2. **Very fine-grained.** We need ns, not µs.
3. **Comparable across processes.** The simulator stamps a packet and the pricer compares against it later (M8).

| Clock | Cost | Unit | Problem |
|---|---|---|---|
| `std::chrono::steady_clock` / `clock_gettime` | ~15–20 ns | ns ✅ | Too slow to call on every message in the hot path |
| **TSC** (`rdtsc`) | ~8 ns (much less when overlapped with other work) | **ticks** ❌ | Fast, but the unit is "ticks", not ns |

The **TSC (Time Stamp Counter)** is a 64-bit counter inside the CPU. It goes up by 1 at a fixed rate (on this
laptop, 2,918,400,000 times per second) from power-on. It's the same counter on every core, so the simulator on
CPU 8 and the pricer on CPU 6 can compare their readings.

So `timing.hpp` provides two things:

```
            hot path (cheap)                         reporting (rare)
  t0 = rdtsc();  ... work ...  t1 = rdtsc();   →   clk.ticks_to_ns(t1 - t0)  →  "1234 ns"
  └──────────── raw ticks, no conversion ───┘       └── TscClock does this ──┘
```

- **The `rdtsc*` functions** grab raw ticks. They're cheap and called millions of times.
- **`TscClock`** answers "how many ns is one tick on *this* machine?". It's worked out once at startup and
  then used to turn tick differences into ns when we print histograms.

### Why `TscClock` has to *measure* the rate
The TSC frequency differs per CPU model (2.9184 GHz here; a server would be something else). You can't hardcode it.
So `calibrate()` does the obvious experiment:

```
read TSC and the OS ns clock          → (tsc=1000,         ns=5000)
sleep 200 ms
read both again                       → (tsc=583,681,000,  ns=200,005,000)

ns_per_tick = (200,005,000 - 5000) / (583,681,000 - 1000) ≈ 0.34266 ns per tick
ghz()       = 1 / ns_per_tick ≈ 2.918 (ticks per ns = GHz)
```
`clock_gettime` is the trusted "ruler" (the kernel already knows the real ns). We use it once to work out the
exchange rate, then never touch it in the hot path.

### The class, member by member
| Member | Meaning |
|---|---|
| `ns_per_tick_` | The exchange rate. It's the only state. |
| `static calibrate(window)` | The **only** way to create a `TscClock`. Runs the experiment above and returns a clock holding the result. It's `static` because no clock exists yet when you call it. |
| private constructor | Stops anyone writing `TscClock{}` and getting an uncalibrated clock that converts everything to 0 ns. |
| `ticks_to_ns(ticks)` | `ticks × ns_per_tick_`. Pass a **difference** (`t1 - t0`), not a raw TSC value. |
| `ghz()` | `1 / ns_per_tick_`. Only for printing and sanity checks (should match `journalctl -k \| grep tsc`). |

Usage:
```cpp
const auto clk = etf::timing::TscClock::calibrate();   // once, at startup (~200 ms)
auto t0 = etf::timing::rdtsc_start();
do_work();
auto t1 = etf::timing::rdtsc_end();
std::printf("%lld ns\n", static_cast<long long>(clk.ticks_to_ns(t1 - t0)));
```

---

## 0b. `rdtsc_end` step by step

```cpp
inline std::uint64_t rdtsc_end(std::uint32_t* cpu = nullptr) noexcept
{
    unsigned int aux;                        // (a)
    const std::uint64_t t = __rdtscp(&aux);  // (b)
    _mm_lfence();                            // (c)
    if (cpu) *cpu = aux & 0xFFFu;            // (d)
    return t;
}
```

**The problem it solves: thread migration.** The OS can move your thread to another core at any time. If
`t0` was read on CPU 4 and `t1` on CPU 6, the time also includes the migration (often µs), so the sample is
garbage. We want to *detect* that.

**(b) `rdtscp` = "rdtsc + P".** It's a different instruction from `rdtsc`, and it does two things:
1. It reads the TSC like `rdtsc`, but waits for all earlier instructions to finish first.
2. It **also** reads a second register, `IA32_TSC_AUX`. The CPU returns that value too, and the intrinsic
   writes it into the variable you pass by pointer (`&aux`). That's why `aux` exists: it's just where the second output goes.

**What is in `IA32_TSC_AUX`?** Whatever the OS put there. Linux sets it per core at boot to:
```
 bits 31..12      bits 11..0
 [ NUMA node ]   [ CPU number ]        value = cpu | (node << 12)
```
**(d) Why mask with `0xFFF`:** `0xFFF` = twelve 1-bits, so `aux & 0xFFF` keeps the low 12 bits (the CPU number)
and drops the node number. Here there's only one NUMA node (0), so the mask changes nothing on this laptop.
On a 2-socket server CPU 40 might be on node 1: `aux = 40 | (1<<12) = 4136`, and `4136 & 0xFFF = 40`.

**Why `cpu` is an optional pointer parameter:** a C++ function returns one value, but we have two results (the time
and the CPU). The usual C/C++ way is an "out-parameter": the caller passes the address of a variable, and the function
fills it in. It defaults to `nullptr` because most callers don't care, and `if (cpu)` skips the write then.

**(c) Why `lfence` after:** `rdtscp` waits for *earlier* instructions, but later ones (for example the next
loop iteration) can still start executing *before* the TSC read and inflate the measurement. `lfence` blocks that.

How it's used:
```cpp
std::uint32_t cpu0, cpu1;
auto t0 = rdtsc_end(&cpu0);   // (rdtscp also works as a start read when you want the CPU id)
work();
auto t1 = rdtsc_end(&cpu1);
if (cpu0 != cpu1) { /* migrated: throw this sample away */ }
```
Once threads are pinned (`sched_setaffinity`, from step 4 on), migration shouldn't happen. The check is how
you *prove* the pinning works.

---

## 1. What was wrong in your draft (worth knowing, these come up again)

| Problem | Why it's wrong |
|---|---|
| `inline` functions declared in the header, defined in `timing.cpp` | An `inline` function must be **defined in every translation unit (TU) that uses it**. `timing_bench.cpp` would only see a declaration, so you get "used but never defined" or a link error. It's also the opposite of what we want: the point of putting them in the header is so the compiler can inline `rdtsc` into the hot loop. |
| `class TscClock { ... }` written again in the `.cpp` | That declares a **second, different** class `::TscClock` in the global namespace. It doesn't implement `etf::timing::TscClock`. Out-of-line definitions look like `TscClock TscClock::calibrate(...) { }` inside `namespace etf::timing { }`. |
| Default argument repeated in the definition | Default args go on the declaration only. Repeating them is an error. |
| `#pragma once` in a `.cpp` | It does nothing there. Include guards are for headers. |
| `#include "timing.hpp"` | The include dir is `include/`, so the path is `"etf/timing.hpp"`. |
| No way to construct `TscClock` with a value | `calibrate()` needs to return a clock with `ns_per_tick_` set, so I added a **private** `explicit TscClock(double)`. The only way to get a clock is to calibrate one: an uncalibrated clock would silently convert everything to 0 ns. |

---

## 2. `timing.hpp`: the three TSC reads

```
rdtsc()        : __rdtsc()                      unordered, cheapest
rdtsc_start()  : lfence; rdtsc                  earlier work finishes before the read
rdtsc_end(cpu) : rdtscp; lfence                 earlier work finishes; later work can't start before the read
```
To measure a region, use `start` before it and `end` after it. Then nothing from the region leaks outside the
two timestamps (Intel's "How to Benchmark Code Execution Times" white paper describes this pattern).

`rdtscp` also writes the `IA32_TSC_AUX` register into `aux`. Linux puts `cpu | (node << 12)` there, so
`aux & 0xFFF` gives the CPU number. If start and end report different CPUs, the thread migrated and the sample is suspect.
The bench warns when that happens.

`ticks_to_ns` is one multiply by a `double`. That's fine for M0. In M8 you'll probably want the integer
version (`(ticks * mult) >> shift`, the same trick the kernel uses for its clocksource) to avoid int↔double conversions
in the hot path. Don't bother yet.

---

## 3. `timing.cpp` step by step

### Objective
`timing.hpp` *declares* two things it can't (or shouldn't) define inline:
1. `mono_ns()`: the trusted "ruler" clock in ns.
2. `TscClock::calibrate()`: measures how many ns one TSC tick is worth.

Both run rarely (at startup, or as a fallback), so they live in a `.cpp`. Nothing here is on the hot path.

### Flow
```
calibrate(200ms)
 ├─ a = sample()            ← one (tsc, ns) pair "right now"
 │     └─ 16× { t0 = rdtsc_start(); ns = mono_ns(); t1 = rdtsc_end(); }  keep tightest
 ├─ sleep 200 ms
 ├─ b = sample()            ← another pair
 └─ return TscClock{ (b.ns - a.ns) / (b.tsc - a.tsc) }     ← ns per tick
```

### Piece by piece

**`mono_ns()`**
```cpp
timespec ts{};
clock_gettime(CLOCK_MONOTONIC, &ts);           // kernel fills {tv_sec, tv_nsec}
return tv_sec * 1'000'000'000 + tv_nsec;       // flatten to one u64 of ns
```
- `CLOCK_MONOTONIC` never jumps backwards. `CLOCK_REALTIME` can, when NTP or the user changes the wall clock. A clock you
  divide by must never jump, so we use MONOTONIC.
- It's a **vDSO** call. The kernel maps a small page of code and data into every process, so this reads the TSC plus the kernel's
  own scaling factors without entering the kernel. That's why it only costs about 15 ns.
- The `static_cast`s are there because `-Wconversion` (and `-Werror`) rejects implicit `long → uint64_t` conversions.

**The anonymous `namespace { ... }`**
`Pair` and `sample()` are helpers that only this file uses. An anonymous namespace gives them *internal linkage*: invisible
to other `.cpp` files, so there are no name clashes at link time. It's the C++ replacement for `static` free functions.

**`sample()`: the subtle part**
We need a TSC value and an ns value that describe **the same instant**. We can't read both at once, so:
```
   t0 ─────── mono_ns() ─────── t1          (all three in TSC ticks except ns)
   |<─────── width = t1 - t0 ──────>|
                 ↑ the ns reading happened somewhere in here
```
- Taking the **midpoint** `t0 + width/2` as "the TSC at the moment ns was read" is off by at most width/2.
- Normally width is about 50 ticks (~17 ns). If an **interrupt** or context switch lands inside, width jumps to
  thousands of ticks and the pairing becomes bad.
- So we try 16 times and keep the **narrowest** bracket. At least one of 16 attempts will almost certainly be
  uninterrupted.
- `best_width = ~0ull` starts at the largest possible u64, so the first attempt always wins.
- Why `(t1 - t0) / 2` and not `(t0 + t1) / 2`: adding two huge u64 values could overflow. It won't for
  centuries here, but it's the safe habit (same as binary search's `lo + (hi-lo)/2`).

**`calibrate()`**
- `sleep_for(window)`: the longer the window, the smaller the *relative* error. About ±20 ns of pairing error over
  200,000,000 ns is 0.1 ppm. 200 ms is a good trade-off for a startup delay.
- `static_cast<double>` on both differences, then divide → `ns_per_tick` (≈ 0.3427).
- `return TscClock{...}` works even though the constructor is private: `calibrate` is a member, so it has access.

### Why not just read `/proc/cpuinfo` or the kernel's "2918.400 MHz"?
You could. The kernel calibrated the same way at boot. But there's no portable, unprivileged API for it, and
measuring it yourself in 200 ms is simple and self-checking. Production systems often do exactly this at startup.

---

## Next
Step 4 (`bench/timing_bench.cpp`) is yours: see `docs/m0-guide.md`. Send it for review when done.
