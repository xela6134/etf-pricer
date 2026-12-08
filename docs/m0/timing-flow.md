# `timing.cpp`: the whole flow, and why `sample_pair()` looks at `t1 - t0`

Written 2026-12-08. Updates `m0-step3-explained.md` §3, which was written before `sample_pair()` existed.

---

## 1. The one problem this file solves

`rdtsc()` is the cheapest clock we have (~7 ns per call), so we want it on the hot path.
But it returns **ticks**, not nanoseconds. A latency of "8 400 ticks" means nothing until
we know **how many ns one tick is**.

So the whole file exists to compute **one number**: `ns_per_tick_`.

```
latency_ns = (t_end - t_start) * ns_per_tick_
```

## 2. How do we get `ns_per_tick`? Compare against a clock that already speaks ns

`CLOCK_MONOTONIC` (our `mono_ns()`) returns real nanoseconds, but costs ~20 ns per call. Too slow
for the hot path, but fine to use **once at startup** as a ruler.

The idea is like timing a car between two marker posts:

```
            moment A                         moment B (200 ms later)
TSC:        a.tsc = 1 000 000 000            b.tsc = 1 583 680 000
MONOTONIC:  a.ns  = 5 000 000 000            b.ns  = 5 200 000 000

ns_per_tick = (b.ns - a.ns) / (b.tsc - a.tsc)
            = 200 000 000 / 583 680 000
            = 0.3427 ns/tick      (= 2.918 GHz)
```

That is all `calibrate()` does:

```cpp
const TscMonoPair a = sample_pair();     // moment A: (tsc, ns)
std::this_thread::sleep_for(window);     // let 200 ms pass
const TscMonoPair b = sample_pair();     // moment B: (tsc, ns)
return TscClock{ Δns / Δtsc };
```

Why sleep 200 ms? Any error in the readings is a fixed few ns. Divided by a long window,
it becomes tiny (see §4). The window could be longer; 200 ms is "accurate enough, start-up fast".

## 3. `sample_pair()`: the part that was confusing

For the formula above to be right, at each moment `tsc` and `ns` must be read **at the same
instant**. But the CPU can't read both at once; `mono_ns()` takes ~20 ns, and sometimes much
longer (an interrupt arrives, or caches are cold after the sleep → ~1 µs).

So we can't know *exactly* when inside the call the ns value was taken. What we **can** do is fence it in:

```
  t0 = rdtsc_start()        ← TSC before
  ns = mono_ns()            ← the ns value was taken somewhere in here
  t1 = rdtsc_end()          ← TSC after

  TSC axis:   t0 |=====[ns read happened somewhere here]=====| t1
                 <------------- width = t1 - t0 ------------->
```

**Key point: `t1 - t0` is not a measurement we want. It is the size of our uncertainty.**
(It is also in *ticks*, not ns. We don't know ns_per_tick yet, so we can't convert it, and we don't need to.)

- Best guess for "the TSC value at the moment `ns` was read" = the **midpoint** `t0 + (t1 - t0)/2`.
- Worst-case error of that guess = half the width.

So:

| this attempt | width `t1 - t0` | error of the midpoint |
|---|---|---|
| normal | ~60 ticks (~20 ns) | ≤ ~10 ns |
| interrupt / cold cache after sleep | ~3 000 ticks (~1 µs) | ≤ ~500 ns, and the read is probably skewed to one side |

That's why the loop does it **16 times and keeps the narrowest bracket**: the narrowest one is the
one where nothing weird happened, so its midpoint is the most trustworthy pairing of (tsc, ns).

```cpp
for (int i = 0; i < 16; ++i) {
    t0 = rdtsc_start(); ns = mono_ns(); t1 = rdtsc_end();
    if (t1 - t0 < best_width) {             // tighter fence than any so far?
        best_width = t1 - t0;
        best = { t0 + (t1 - t0) / 2, ns };  // keep (midpoint tsc, ns)
    }
}
```

Why `rdtsc_start`/`rdtsc_end` (with `lfence`/`rdtscp`) and not plain `rdtsc`? Plain `rdtsc` can be
reordered by the CPU to execute *inside* or *after* the `mono_ns()` call, and then it no longer fences
anything. The fenced versions guarantee `t0` really is before and `t1` really is after.

## 4. Why this matters: the error budget

Error in `ns_per_tick` ≈ (error at A + error at B) / window.

| how each pair is read | error per end | over 200 ms window |
|---|---|---|
| `sample_pair()` (best of 16, midpoint) | ~10 ns | 20 ns / 200 ms = **0.1 ppm** |
| one naive read, slow first read after sleep | ~1 µs | 1 µs / 200 ms = **5 ppm** |

5 ppm sounds small, but it is exactly the fake drift you saw in step 4d before the fix
(`m0-quiz-explained.md` §3). For tick-to-FV latencies of a few µs, either is fine. The point is that
the tool shouldn't lie when you check it.

## 5. The whole program flow (`bench/timing_bench.cpp` using `timing.cpp`)

```
main()
 ├─ pin_to(4)                     stay on one P-core (frequency/caches stay stable)
 ├─ rdtsc_end(&cpu)               check: really on CPU 4?
 ├─ TscClock::calibrate()         ── §2 ──
 │    ├─ sample_pair()  → a       ── §3 ── 16 fenced reads, keep tightest
 │    ├─ sleep 200 ms
 │    ├─ sample_pair()  → b
 │    └─ ns_per_tick = (b.ns - a.ns) / (b.tsc - a.tsc)
 ├─ ns_per_call(rdtsc / rdtsc_start / rdtsc_end / mono_ns)
 │       time 10M calls in ticks, convert with ns_per_tick → cost of each clock
 └─ drift check (4d)
         sample_pair(), sleep 5 s, sample_pair()
         compare "elapsed by TSC × ns_per_tick" vs "elapsed by MONOTONIC"
         → ppm. Near 0 = the calibration was good.
```

## 6. Small design notes

- **Private constructor + `static calibrate()`**: the only way to get a `TscClock` is to calibrate one,
  so you can never end up with an uncalibrated clock (`ns_per_tick_ == 0`) by accident.
- **Calibrate once, at startup, off the hot path.** In M8 each process (simulator, feed handler, pricer)
  will calibrate at startup. All cores share one TSC on a single socket, so a `send_tsc` from the
  simulator can be subtracted from an `rdtsc()` in the pricer and converted with the pricer's `ns_per_tick`.
- **Fun fact:** `mono_ns()` itself reads the TSC internally (vDSO) and converts it using the kernel's
  own multiplier. So calibration is really "learning the kernel's conversion factor" so we can do the
  conversion ourselves, later, off the hot path.

## Check yourself (no need to answer in writing)

- [ ] If `mono_ns()` got an interrupt in the middle, what happens to `t1 - t0` for that attempt, and does it get picked?
- [ ] Why use the midpoint instead of `t0` or `t1`?
- [ ] If the window were 2 s instead of 200 ms, would the error in ppm go up or down? Why?
