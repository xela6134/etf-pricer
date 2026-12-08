# M0 quiz: extra explanations

## 1. Q4-c, simpler: why `template <class F>` instead of a function pointer?

### The short version
The template version lets the compiler **see which function `f` is**, so it can paste the body of `f` directly into
the loop. The function-pointer version only gives the compiler **an address**, so every iteration has to
*jump* to that address and back. That jump costs about as much as a large part of what we are measuring.

### Step by step
Every lambda has its **own unique type**, even if two of them look identical:

```cpp
auto a = [] { return rdtsc(); };      // type: some unnamed class, call it Lambda_A
auto b = [] { return mono_ns(); };    // a different unnamed class, Lambda_B
```

**Template version** (what you wrote):

```cpp
template <class F>
double ns_per_call(const TscClock& clk, F f) { ... acc += f(); ... }
```

The compiler generates a **separate copy** of `ns_per_call` for each lambda: `ns_per_call<Lambda_A>`,
`ns_per_call<Lambda_B>`, and so on. Inside `ns_per_call<Lambda_A>`, `f()` can only ever mean "run Lambda_A's body".
The compiler knows that body is `return rdtsc();`, so it inlines it. After optimisation the hot loop is just:

```
loop:  rdtsc            ; the thing we want to measure
       add  acc, ...
       dec  i / jnz loop
```

No call, no return. The only thing in the loop is the code being measured.

**Function-pointer version:**

```cpp
double ns_per_call(const TscClock& clk, std::uint64_t (*f)()) { ... acc += f(); ... }
```

There is **one** copy of `ns_per_call` for everything. Inside it, `f` is just a number (an address) held in a
register. The compiler can't know which function that is, so the loop becomes:

```
loop:  call *%rbx       ; indirect call: jump to whatever address is in rbx
         (inside: rdtsc, ret)
       add  acc, ...
       dec  i / jnz loop
```

Each iteration now also pays for: an indirect call, a return, the CPU predicting where the indirect jump goes,
and the registers the call may overwrite. That's roughly 1–2 ns. When `rdtsc` itself is ~5 ns, the result is off by
20–40%, so you would be measuring "rdtsc + call overhead" instead of "rdtsc".

### Analogy
- Template = a recipe printed with the ingredient already filled in ("add 2 eggs").
- Function pointer = a recipe that says "see page 47 for the ingredient": every time, you flip to page 47 and back.

### One honest caveat
At `-O2`, GCC *sometimes* still inlines the pointer version: if it inlines all of `ns_per_call` into `main`, it
can see that the pointer is always `&some_function` and turn the call back into a direct one. But that's an
optimisation it *may* make. **The template guarantees it.** In benchmarks and hot paths, you want the guarantee.

### How to check it yourself (optional, 2 min)
```bash
objdump -d --no-show-raw-insn -C build/<your-release-dir>/bench/timing_bench | less
# search (/) for "ns_per_call": with the template you'll see rdtsc inside the loop,
# with a function pointer you'd see "call *%r.." instead
```

### Why this matters later
It's the same idea as **CRTP vs `virtual`** in M6. `virtual` is an indirect call through a vtable (like the
function pointer). CRTP is a template, so the compiler knows the exact type and inlines the call (like `F f`).

---

## 2. SMT and P-cores (Q3-b), and how HFT uses them

### Physical core vs logical CPU
A **physical core** is the real hardware: execution units (adders, multipliers, load/store units), the pipeline,
branch predictor, its own L1 and L2 cache.

A **logical CPU** is what Linux sees and schedules onto (CPU 0, 1, 2, ... in `lscpu`).

Without SMT: 1 physical core = 1 logical CPU.

### SMT (Simultaneous Multi-Threading)
Intel's brand name for SMT is **Hyper-Threading**. With SMT, **one physical core pretends to be two logical CPUs**.

```
           Physical P-core #2
   ┌──────────────────────────────────┐
   │  CPU 4: own registers, own IP    │  ← only these are duplicated
   │  CPU 5: own registers, own IP    │
   │ ──────────────────────────────── │
   │  SHARED: execution units,        │
   │          L1 cache (48 KB),       │
   │          L2 cache (1.25 MB),     │
   │          branch predictor, TLB   │
   └──────────────────────────────────┘
```

Only the "who am I" state (registers, instruction pointer) is duplicated. Everything that does the actual work
is **shared**.

**Why it exists:** a single thread often leaves the core idle, e.g. waiting ~80 ns on a cache miss. With SMT the
second thread can use the idle execution units in the meantime. Good for **total throughput** (maybe +20–30% for
a web server or a compile job).

**Why it's bad for latency:** when both siblings are busy, they compete for the same execution units and the same
L1/L2. Each thread's speed now depends on what the *other* thread happens to be doing → slower and, worse,
**unpredictable** (jitter). That's the answer to Q3-b: CPUs 4 and 5 are the same physical core, so feed handler
and pricer would slow each other down.

On your laptop the sibling pairs are `(0,1) (2,3) (4,5) ... (10,11)`. Check any CPU with:
```bash
cat /sys/devices/system/cpu/cpu4/topology/thread_siblings_list   # prints 4-5
```

### P-cores vs E-cores
Since 2021 (Alder Lake), Intel desktop/laptop chips are **hybrid**: two kinds of core on one chip.

| | P-core (Performance) | E-core (Efficiency) |
|---|---|---|
| Your CPUs | 0–11 (6 cores × 2 SMT) | 12–15 (4 cores) |
| Design | big, wide out-of-order core | smaller, simpler core |
| Max clock | 4.7–4.9 GHz | 3.6 GHz |
| SMT | yes | no |
| L2 | 1.25 MB **per core** | 2 MB **shared by all 4** |
| Purpose | fast single-thread work | lots of background work at low power |

Same code on an E-core runs noticeably slower, and Linux may move a thread between P and E cores. So for
benchmarks and hot threads: P-cores only, pinned.

### How HFT firms use this
1. **Servers usually aren't hybrid.** Trading servers run server CPUs (e.g. Intel Xeon, AMD EPYC) that have one
   kind of core, so P vs E mostly doesn't apply in prod. The lesson that carries over is: **know your exact core
   topology** (which logical CPUs share a core, a cache, a NUMA node) and place threads on purpose.
2. **SMT is often turned off**, either in the BIOS, or by leaving every hot core's sibling idle (isolated and
   unused). You give up some throughput to get a whole core and its L1/L2 for one thread, with nothing else
   interfering.
3. **One hot thread per physical core, pinned, busy-polling.** Typical layout: feed handler on one core, strategy /
   pricer on another, order gateway on a third, all isolated from the Linux scheduler (`isolcpus`, `nohz_full`).
   The OS, logging and other housekeeping get their own cores (often core 0) away from the hot ones.
4. **Clock speed beats core count.** For latency, a few very fast cores with a big L3 matter more than many slow
   ones. That's the server equivalent of "P-core, not E-core".
5. **Same socket as the NIC.** On multi-socket servers, hot threads go on the socket (NUMA node) the network card
   is attached to, so packets don't cross between sockets. (Your laptop has one socket, so this doesn't apply.)

### What we do in this project
- Hot threads on different physical P-cores: CPUs **4, 6, 8**. Siblings 5, 7, 9 stay idle. CPUs 0/1 for the OS.
- In **M8** you can actually turn SMT off on this laptop at runtime (reversible, no reboot) and measure the
  difference:
  ```bash
  cat /sys/devices/system/cpu/smt/control          # "on"
  echo off | sudo tee /sys/devices/system/cpu/smt/control   # siblings disappear
  echo on  | sudo tee /sys/devices/system/cpu/smt/control   # back to normal
  ```
- An optional experiment, also in M2/M8: put the two ring-buffer threads on siblings (4,5) vs separate cores
  (4,6) vs a P-core and an E-core (4,12), and compare latency histograms.

---

## 3. Why the drift check shows ~ −0.2 to −0.5 ppm (measured 2026-12-07)

**Short answer:** `calibrate()` is fine. The error comes from the **drift check itself**: its last clock read
happens right after the thread wakes from `sleep_for(5s)`, and that first read is slow.

### The evidence (scratch experiments on CPU 4)
| Experiment | Result |
|---|---|
| 40 × 200 ms calibrations vs one 8 s reference | agree within **±0.07 ppm** (sd 0.02): calibration is accurate |
| Same drift check, but the end pair taken best-of-16 like `calibrate()` | **−0.01 to −0.03 ppm** |
| Your `timing_bench`, 4 runs | **−0.18 to −0.23 ppm**, always negative |
| Time of `rdtsc` + `clock_gettime`, right after waking from sleep | **519 / 1536 / 9065 ns** on the first call, then ~40 ns |

### What happens
```cpp
const std::uint64_t tsc0 = rdtsc_start();   // core is hot (benchmarks just ran): fast
const std::uint64_t ns0  = mono_ns();
std::this_thread::sleep_for(5s);            // core goes idle → deep C-state
const std::uint64_t tsc1 = rdtsc_start();   // first instruction after wake-up
const std::uint64_t ns1  = mono_ns();       // ← slow: ~1–9 µs late
```
While the thread sleeps, the core drops into a deep idle state (C6/C10): clock stopped, voltage lowered, and its
L1/L2 contents lost. When it wakes, it starts at a low frequency, and `clock_gettime`'s code and the kernel's
timekeeping data (the vDSO `vvar` page) are no longer in cache or the TLB. So `ns1` is read about 1 µs after
`tsc1`. The mono interval looks 1 µs longer than the TSC interval, and −1 µs / 5 s = **−0.2 ppm**. Your earlier
−0.5 ppm was just a slower wake-up (~2.5 µs). The start pair runs while the core is hot, so the two errors don't
cancel. That's also why the sign is always negative.

`calibrate()` avoids this because `sample()` takes 16 bracketed reads and keeps the tightest. The slow first read
is thrown away.

### Lessons
1. **"Clock A vs clock B" errors are usually in how you read them, not in the clocks.** Read a pair the same way
   at both ends: bracketed, best-of-N.
2. **The first operation after a sleep is slow** (µs, not ns). This is exactly the "cold wake-up" that HFT avoids
   by **busy-polling** instead of sleeping or blocking. A sleeping core costs microseconds to wake up. M5/M8 measure
   this for real (blocking `recv` vs busy-poll), and M8 shows how prod also limits deep C-states.
3. Side note: `CLOCK_MONOTONIC` is adjusted by NTP (`systemd-timesyncd`). On this box it runs ~4.8 ppm slower than
   `CLOCK_MONOTONIC_RAW`. That cancels here because `calibrate()` and the drift check both use MONOTONIC. It would
   **not** cancel if you calibrated against one clock and compared against the other.

### Fix (done by Claude 2026-12-07)
`sample()` moved out of `timing.cpp`'s anonymous namespace and became public as `etf::timing::sample_pair()`
(returns `TscMonoPair{tsc, ns}`). `calibrate()` and both drift-check reads now use it.

### After the fix: the rest is NTP, not an error
The −0.2 ppm went away, but a steady **+0.1 ppm** was left. Tracking it down:

| Test | Result | Conclusion |
|---|---|---|
| Calibration window 200 ms vs 1000 ms | +0.06–0.08 ppm both | not a calibration error (that would shrink 5×) |
| Drift window 5 s vs 20 s | +0.08 → +0.28 ppm | not an endpoint error (that would *shrink* with a longer window) |
| Same 20 s check vs `CLOCK_MONOTONIC_RAW` | **+0.003 ppm** | TSC and the raw clock agree almost perfectly |
| Same 20 s check vs `CLOCK_MONOTONIC` | +0.25 ppm | the difference comes from `CLOCK_MONOTONIC` |

`systemd-timesyncd` keeps adjusting how fast `CLOCK_MONOTONIC` runs to keep the system clock in line with the NTP
server. Its frequency correction was −2.95 ppm in the morning and +0.97 ppm when re-checked
(`timedatectl show-timesync -p Frequency`, units of 2⁻¹⁶ ppm). So MONOTONIC's speed changes slightly *during*
the measurement. The TSC is the steady one.

**Lesson:** `CLOCK_MONOTONIC` never jumps backwards, but its rate is adjusted by NTP. `CLOCK_MONOTONIC_RAW` is the
unadjusted hardware rate. For "is the TSC consistent?" checks, compare against RAW. For "what time is it in
the real world?", the NTP-adjusted clocks (MONOTONIC/REALTIME) are the right ones. In prod, PTP plays the NTP
role with ~100× more precision, and it adjusts the clock in exactly this way.
