# M0 check questions

**How to use:** answer each question in your own words (a few sentences, in the terminal or under "Your answer")
*before* opening the model answer. Send me your answers first; I'll mark them and record the results in `CLAUDE.md`.
For later revision, re-answer from memory and compare against the model answers.

Your data from M0 (CPU 4, AC power), needed for Q2:

| Mode | TSC GHz | rdtsc | lfence; rdtsc | rdtscp; lfence | clock_gettime |
|---|---|---|---|---|---|
| `off` (EPP balance_performance, turbo on) | 2.9184 | 7.54 ns | 10.36 | 14.15 | 14.58 |
| `on` (EPP performance, turbo on) | 2.9184 | 5.40 ns | 8.06 | 11.00 | 11.32 |
| `on --no-turbo` (P-core capped at 2.4 GHz) | 2.9184 | 10.95 ns | 16.42 | 22.47 | 23.16 |

---

## Q1. Ordering of timestamp reads
`rdtsc_start()` is `lfence; rdtsc` and `rdtsc_end()` is `rdtscp; lfence`.
(a) What goes wrong if you time a short piece of code with plain `rdtsc()` at both ends?
(b) Why is the `lfence` *before* the read at the start, but *after* the read at the end?
(c) If plain `rdtsc` is "wrong", why will we use it in the hot path in M8?

Your answer:

<details><summary>Model answer</summary>

(a) `rdtsc` isn't ordered with the instructions around it. The out-of-order CPU can execute it before earlier
instructions have finished, or let later instructions start before it. So the timed region can include work from
outside it, or miss work inside it. For a region of a few ns, that error (tens of cycles) is as big as the thing
you're measuring.

(b) At the **start** you want everything *before* the timed region finished before you read the clock, so the
fence goes first (`lfence` waits for all earlier instructions, then `rdtsc` runs). At the **end** you want everything
*inside* the region finished (`rdtscp` already waits for earlier instructions) **and** nothing after the region to
start early, so the fence goes after the read. The fences point "outward" from the timed region.

(c) In the hot path the timestamp is part of the work, not a measurement of a tiny region. We timestamp events
microseconds apart (packet sent → fair value updated), so an error of ~10–20 ns is negligible, and fences would
stall the pipeline on every message and slow the real work. It's a trade: ordering precision vs cost.
</details>

---

## Q2. What the TSC measures
Look at the table above.
(a) Why is the TSC frequency identical in all three modes while every ns/call number changes?
(b) Estimate how many **core cycles** one `rdtsc` costs, using two different rows. What core frequency did you assume for each, and do the answers agree?
(c) Benchmark A was run with turbo off and benchmark B with turbo on, and B is "1.8× faster". What can you conclude?

Your answer:

<details><summary>Model answer</summary>

(a) This CPU has an **invariant TSC**: it ticks at a fixed rate (2.9184 GHz) set at boot, regardless of the cores'
current frequency, power state or turbo. So it measures **wall-clock time**, not work done. `rdtsc` and friends cost
a fixed number of *core* cycles, and a core cycle takes more or less wall time depending on the core clock. That's
why the ns numbers move.

(b) `on`: 5.40 ns × ~4.9 GHz (CPU 4 is a favoured P-core, max turbo) ≈ **26 cycles**.
`--no-turbo`: 10.95 ns × 2.4 GHz (the P-core base frequency, the cap with turbo off) ≈ **26 cycles**.
They agree, so the instruction cost is constant in cycles. The ratio 10.95 / 5.40 = 2.03 matches 4.9 / 2.4 = 2.04.
(`off`: 7.54 ns → the core was only around 3.5 GHz, because `balance_performance` ramps up more slowly.)
To count cycles directly instead of inferring them, use `perf stat -e cpu_core/cycles/`.

(c) Nothing about the code. Turbo alone can explain a ~2× difference. Results are only comparable under the same
settings, which is why `bench_setup.sh` prints the state and you record it with every result.
</details>

---

## Q3. Pinning on a hybrid CPU
(a) What could happen to a benchmark if the thread isn't pinned? Give two separate effects.
(b) Why not pin two hot threads (e.g. feed handler and pricer) to CPUs 4 and 5?
(c) Why not use CPU 13 for a hot thread?
(d) How does `rdtsc_end(&cpu)` let you detect a migration during a measurement?

Your answer:

<details><summary>Model answer</summary>

(a) The scheduler can migrate it mid-run. (1) It lands on a core with cold L1/L2 caches and TLB, so the next
stretch of the run is slower. (2) It may land on a different *kind* of core (E-core at 3.6 GHz max vs P-core
4.9 GHz) or a core at a different current frequency, so one result mixes two speeds. Also: another process may share
or preempt the core, adding random gaps.

(b) CPUs 4 and 5 are **hyperthread siblings**: the same physical core. They share execution units, L1 and L2, so each
thread slows the other down and their latency becomes unpredictable. Hot threads go on different physical P-cores
(4, 6, 8).

(c) CPU 13 is an **E-core**: lower max clock (3.6 GHz), simpler pipeline, and the four E-cores share one L2. Same code
runs noticeably slower and less predictably there.

(d) `rdtscp` also returns `IA32_TSC_AUX`, which Linux sets per core to `cpu | (node << 12)`. Read it at the start and
at the end of a measurement. If the CPU numbers differ, the thread moved, so discard that sample.
</details>

---

## Q4. Benchmark methodology (`ns_per_call`)
(a) Why do we time 10M calls between two timestamps instead of timing each call and averaging?
(b) What does `g_sink = acc;` prevent? In your demo, what was the result without it?
(c) Why is `ns_per_call` a template taking `F f` instead of a function taking `std::uint64_t (*f)()`?
(d) Your first version built cleanly even though `clk` was unused and a conversion was missing. Why?

Your answer:

<details><summary>Model answer</summary>

(a) Reading the clock costs ~5–15 ns, as much as one call being measured. Timing each call would mostly measure
the clock itself, plus noise. Two timestamps around 10M calls spread that overhead over 10M calls, so it disappears.
(Warm-up runs first so caches and branch predictors are warm.)

(b) The compiler may remove computation whose result is never observed (the "as-if" rule). Writing to a `volatile`
is observable, so `acc` and the loop producing it must be computed. Demo: 26 ticks without a sink (loop deleted)
vs 124 M ticks with it. Not for threads: that's `std::atomic`.

(c) Each lambda has its own type. The template is instantiated per lambda, so `f()` is a direct, inlinable call
and costs nothing. A function pointer is an indirect call (~1–2 ns, harder to inline), which would distort an ~5 ns
result. This is the same "static vs dynamic dispatch" idea as CRTP vs virtual in M6.

(d) A template body isn't fully compiled until it's **instantiated** (called with real types). Nothing called
`ns_per_call` yet, so warnings and errors that depend on `F` stayed hidden. Always instantiate a template once (a
call or a test) before trusting a clean build.
</details>

---

## Q5. Build setup and measurement validity
(a) Why are warnings (`-Werror` etc.) attached to a target (`etf_warnings`) instead of set globally?
(b) Why are ASan and TSan separate builds rather than one "sanitizer" build?
(c) We build with `-march=native`. Why can't a production trading system just do that?
(d) Your drift check gave about −0.5 ppm. Where does that error come from, and when would it matter?

Your answer:

<details><summary>Model answer</summary>

(a) Third-party code we compile (GoogleTest in M1) won't pass *our* strict `-Werror`. Per-target flags apply only to
our code.

(b) ASan and TSan both use shadow memory with incompatible layouts and runtimes. They can't be linked into one
binary. (UBSan can go together with ASan, which is what our `asan` option does.)

(c) `-march=native` uses every instruction the *build* machine supports. Production binaries are built once and
deployed to a fleet. If any target machine lacks an instruction (e.g. AVX-512 on some, not others), the program
crashes with SIGILL. Prod picks a fixed `-march` matching the oldest machines in the fleet.

(d) *(Corrected 2026-12-07 after measuring; see `m0-quiz-explained.md` §3.)* It isn't real drift, and it isn't
`calibrate()` either: `calibrate()` is accurate to ~0.02 ppm. The error is in the **drift check's end reading**.
`tsc1 = rdtsc_start(); ns1 = mono_ns();` runs right after a 5 s sleep. The core has been in a deep idle state with
cold caches, so that first `clock_gettime` takes 0.5–9 µs instead of ~40 ns. `ns1` is read late, the mono interval
looks ~1–2.5 µs too long, and 1 µs / 5 s = 0.2 ppm. The start pair runs while the core is hot, so the error
doesn't cancel. Fix: read the end pair the way `calibrate()` does (best of N, take the midpoint). After that fix, ~+0.1 ppm
remains, and that part is real: NTP is adjusting the speed of `CLOCK_MONOTONIC` (vs `CLOCK_MONOTONIC_RAW` the drift is 0.003 ppm). Doesn't matter
for latency (5 µs × 0.5 ppm = 2.5 ps); a real calibration error this size would matter when converting TSC to
wall-clock hours later (0.5 ppm × 6 h ≈ 11 ms).
</details>

---

## Results (filled in after marking)

| Q | Result | Notes |
|---|---|---|
| 1 | | |
| 2 | | |
| 3 | | |
| 4 | | |
| 5 | | |
