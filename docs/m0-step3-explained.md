# M0 step 3: what was written and why

Code written for you (you were stuck): `include/etf/timing.hpp`, `src/timing.cpp`. Read them along with this file.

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

## 3. `timing.cpp`: calibration

```
a = (tsc, ns)  ->  sleep 200 ms  ->  b = (tsc, ns)
ns_per_tick = (b.ns - a.ns) / (b.tsc - a.tsc)
```
The subtle part is **`sample()`**. A `(tsc, ns)` pair is only useful if both values describe the same instant.
If an interrupt lands between the two reads, they don't. So:
1. Bracket `mono_ns()` with `rdtsc_start()` / `rdtsc_end()`.
2. Repeat 16 times and keep the **narrowest** bracket (the one with no interrupt in it).
3. Use the midpoint of the bracket as the TSC value.

The error is about 20 ns of bracket width over a 200 ms window, which is about 0.1 ppm. Step 4's drift check will confirm it (expect about 0 ppm). The kernel's value to compare against: `journalctl -k | grep -i tsc` → 2918.4 MHz.

---

## Next
Step 4 (`bench/timing_bench.cpp`) is yours: see `docs/m0-guide.md`. Send it for review when done.
