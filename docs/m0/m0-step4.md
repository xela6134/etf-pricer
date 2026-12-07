# M0 step 4: timing benchmark (learning doc)

You write `bench/timing_bench.cpp`. This doc explains the files involved, the order of work, and every piece of
syntax you'll need, each with a small standalone example (deliberately *not* the project solution).
It grows as you work through step 4: questions, mistakes and results go in §7.

Related: `docs/m0-guide.md` (step list + gotchas), `docs/m0-step3-explained.md` (how `timing.hpp` works).

---

## 1. What step 4 is for

Before using a clock to time anything, measure the clock itself:

| Question | Why it matters later |
|---|---|
| What's the TSC frequency? (4a) | Every tick→ns conversion in M2/M8 depends on it. If calibration is wrong, every latency number is wrong. |
| Am I really on the core I asked for? (4b) | All later benchmarks and hot threads are pinned. You need to know how to pin and how to check it. |
| How many ns does one clock read cost? (4c) | A clock that costs 15 ns can't fairly time a 20 ns operation. This tells you which clock to use where. |
| Does the TSC drift against the OS clock? (4d) | Confirms that one calibration at startup is good for the whole run. |

---

## 2. The files and what each one does

| File | Role | Do you edit it in step 4? |
|---|---|---|
| `include/etf/timing.hpp` | **Interface + hot-path code.** `rdtsc()`, `rdtsc_start()`, `rdtsc_end()`, `mono_ns()` declaration, `TscClock` class. Inline functions live here so they can inline into your loops. | No. You only *call* it. |
| `src/timing.cpp` | **Implementation of the slow parts:** `mono_ns()` (wraps `clock_gettime`) and `TscClock::calibrate()` (sleeps ~200 ms). | No |
| `bench/timing_bench.cpp` | **Your program.** Has a `main()`, calls the functions above, prints results. | **Yes, this is step 4** |
| `CMakeLists.txt` | Says: build `src/timing.cpp` into library `etf_core`; build `bench/timing_bench.cpp` into executable `timing_bench`, linked with `etf_core`. | No |
| `CMakePresets.json` | Named build configurations (`gcc-release`, `clang-release`, `gcc-asan`, …), each with its own output folder. | No |
| `build/<preset>/` | Generated. Holds compiled objects and the `timing_bench` executable. Never edit or commit. | No |

How they connect:
```
timing.hpp ──#include──> timing.cpp      ──compile──> libetf_core.a ─┐
     └──────#include──> timing_bench.cpp ──compile──> timing_bench.o ┴─link──> build/gcc-release/timing_bench
```
`#include` is a copy-paste of the header text. That's why `timing_bench.cpp` can call the `inline` functions
directly, and gets `mono_ns()` / `calibrate()` from the library at link time.

---

## 3. Build and run

From the project root (`~/dev/etf-pricer`):
```bash
cmake --build build/gcc-release && ./build/gcc-release/timing_bench
```
- Compile errors appear before the program runs. With `-Werror`, **warnings are errors**, so an unused variable stops the build.
- Other builds: `build/clang-release`, `build/gcc-asan`, `setarch -R ./build/gcc-tsan/timing_bench`.
- If `build/<preset>` doesn't exist: `cmake --preset <preset>` once.
- Compare the TSC frequency with: `journalctl -k | grep -i tsc` → `Detected 2918.400 MHz TSC`.

---

## 4. Plan: do 4a → 4d in order, build + run after each

### 4a. Calibrate and print
- [ ] **Do:** in `main`, create a `TscClock` by calling its static `calibrate()` function, then print `ghz()` with `std::printf`.
- **Why:** smallest program that exercises the whole chain (header, library, link, run).
- **Check:** prints ≈ `2.9184` GHz; the program pauses ~0.2 s (that's the calibration sleep).
- **Syntax you need:** §5.1 (static member functions), §5.2 (`auto`), §5.3 (`printf`).

### 4b. Pin to CPU 4
- [ ] **Do:** fill in `pin_to()`, call `pin_to(4)` as the *first* thing in `main`, then read the CPU number with
  `rdtsc_end(&cpu)` and print it. Remove `[[maybe_unused]]` and `(void)cpu;` from `pin_to`.
- **Why:** the scheduler moves threads between cores. A move during a measurement mixes two cores' caches and clock
  speeds (P-core 4.9 GHz vs E-core 3.6 GHz) into one number. Pin first so calibration also runs on CPU 4.
- **Check:** prints `4`. Try `pin_to(13)` (an E-core) and `pin_to(99)` (doesn't exist → your error path should fire).
- **Syntax you need:** §5.4 (CPU sets + `sched_setaffinity`), §5.5 (system-call error handling), §5.6 (out-parameters via pointer).

### 4c. Cost per call of each clock
- [ ] **Do:** implement `ns_per_call()` (TODOs in the file). First call it for `rdtsc` only and print one row. Then add `rdtsc_start`, `rdtsc_end`, `mono_ns`.
  Remove the placeholders (`(void)clk; (void)f;`, `[[maybe_unused]]` on `g_sink`).
- **Why:** one read is ~8 ns, about the same as the measuring overhead, so a single measurement is noise. Time 10M calls between two timestamps and divide.
- **Check:** roughly 5–10 ns (`rdtsc`), 10–15 (`lfence;rdtsc`), 10–15 (`rdtscp;lfence`), 15–25 (`clock_gettime`). If `rdtsc` shows < 1 ns, the compiler removed or reordered something.
- **Syntax you need:** §5.7 (lambdas), §5.8 (templates taking a callable), §5.9 (`constexpr`, digit separators), §5.10 (`volatile`), §5.11 (casts + integer division).

### 4d. Drift check
- [ ] **Do:** take a `(tsc, ns)` pair, sleep 5 s, take another, compare TSC-derived elapsed ns against `mono_ns` elapsed. Print ppm.
- **Why:** if the TSC and `CLOCK_MONOTONIC` disagree over time, a startup calibration goes stale over a trading day.
- **Check:** |ppm| < 1. Run it 3 times; the sign may flip, which is fine (that's calibration noise).
- **Syntax you need:** §5.12 (`std::chrono` + `sleep_for`), §5.11 (signed/unsigned subtraction).

---

## 5. Syntax primer

### 5.1 Static member functions, private constructors
`TscClock`'s constructor is private, so `TscClock c;` doesn't compile. The only way to get one is the static
"factory" function, called on the **class name**, not on an object:
```cpp
class Celsius {
public:
    static Celsius from_fahrenheit(double f) { return Celsius{(f - 32) / 1.8}; }
    double value() const { return v_; }
private:
    explicit Celsius(double v) : v_{v} {}
    double v_;
};

Celsius c = Celsius::from_fahrenheit(212.0);   // Class::function(args)
double x = c.value();                          // then normal member calls with a dot
```
**Default arguments:** `calibrate(std::chrono::milliseconds window = std::chrono::milliseconds{200})` means you
can call `calibrate()` with no arguments and get 200 ms, or pass your own (`calibrate(std::chrono::milliseconds{500})`).

### 5.2 `auto` and `const auto`
`auto` = "compiler, work out the type from the right-hand side". `const` = can't be changed afterwards.
```cpp
const auto c = Celsius::from_fahrenheit(212.0);   // type is Celsius
auto n = 10'000'000;                               // type is int
```
Use `const` by default for values you don't modify. It documents intent and catches mistakes.

### 5.3 `std::printf`
Format string + arguments. `%` placeholders are filled in order:

| Specifier | Type | Example output |
|---|---|---|
| `%d` | `int` | `4` |
| `%u` | `unsigned int` / `std::uint32_t` | `4` |
| `%f`, `%.3f` | `double` (3 decimals) | `2.918` |
| `%+.2f` | `double`, always show sign | `+0.07` |
| `%s`, `%-20s` | C string, left-aligned in 20 columns | `rdtsc               ` |
| `%8.2f` | `double`, right-aligned in 8 columns | `    8.07` |
| `%llu` | `unsigned long long` | `5000117634` |

```cpp
std::printf("%-10s %8.2f\n", "pi", 3.14159);   // "pi             3.14"
```
- `\n` = newline (printf doesn't add one).
- For `std::uint64_t`, cast to be portable: `std::printf("%llu\n", static_cast<unsigned long long>(x));`
- **Type mismatch is UB** (e.g. passing a `double` to `%d`). GCC warns about it with `-Wall`; read the warning.
- Why `printf` rather than `std::cout`: compact for aligned tables. Either is fine for a benchmark.

### 5.4 CPU sets and `sched_setaffinity` (Linux, from `<sched.h>`)
A `cpu_set_t` is a bitmask: bit *n* set = "this thread may run on CPU *n*". You don't touch the bits directly;
C macros do it:
```cpp
cpu_set_t set;            // uninitialised bitmask (garbage)
CPU_ZERO(&set);           // clear every bit
CPU_SET(2, &set);         // allow CPU 2
CPU_SET(3, &set);         // ...and CPU 3 (now the thread may run on either)
CPU_ISSET(2, &set);       // test a bit → nonzero if set
```
Applying it:
```cpp
int rc = sched_setaffinity(0, sizeof(set), &set);
//                         │   │             └─ pointer to the mask
//                         │   └─ size of the mask in bytes
//                         └─ 0 = "the calling thread" (otherwise a thread/process id)
```
- These macros come from glibc and need `_GNU_SOURCE`; `g++` defines it automatically, so it just works.
- See it from outside: while the program runs, `taskset -cp $(pgrep timing_bench)` prints its allowed CPUs.
- Reading: `man sched_setaffinity`, `man CPU_SET`. Background: TLPI ch. 35.4.

### 5.5 System-call error handling
Linux C APIs almost all follow one convention: **return 0 (or a valid value) on success, -1 on failure, and set
the global `errno`** to say why. `std::perror("label")` prints `label: <message for errno>`.
```cpp
#include <cstdio>   // std::perror
#include <cstdlib>  // std::exit
#include <unistd.h> // chdir

if (chdir("/does/not/exist") != 0) {
    std::perror("chdir");   // prints: chdir: No such file or directory
    std::exit(1);           // end the program with status 1 (nonzero = failure)
}
```
`std::exit` ends the program from anywhere, even inside a helper function. (`return 1;` only works in `main`.)
Habit for the whole project: **every system call's return value gets checked.** Unchecked failures of
`shm_open`/`mmap`/`setsockopt` in M3–M5 make for confusing bugs.

### 5.6 Out-parameters via pointer
A C++ function returns one value. `rdtsc_end` wants to give back two (timestamp + CPU number), so the second
goes through a pointer you pass in:
```cpp
int divide(int a, int b, int* remainder = nullptr) {
    if (remainder) *remainder = a % b;   // write through the pointer only if one was given
    return a / b;
}

int r;
int q = divide(17, 5, &r);   // &r = "address of r" → q = 3, r = 2
int q2 = divide(17, 5);      // don't care about the remainder
```
`std::uint32_t cpu; rdtsc_end(&cpu);` works the same way.

### 5.7 Lambdas
A lambda is an unnamed function you write inline:
```cpp
auto square = [](int x) { return x * x; };
square(4);                       // 16

auto answer = [] { return 42; }; // no parameters → () can be omitted
```
- `[]` = capture list. Empty = uses nothing from the surrounding scope. `[&]` = can use local variables by reference.
- Why use them in step 4: `ns_per_call(clk, [] { return rdtsc(); })` passes "the thing to measure" as an argument.
- Wrap even simple functions: `[] { return rdtsc_end(); }` works, but passing `rdtsc_end` directly does not (default args aren't part of a function pointer's type).

### 5.8 Function templates that take a callable
```cpp
template <class F>          // F = "whatever type the caller passes"
int call_twice(F f) {
    return f() + f();       // works for anything callable with () that returns something addable
}

call_twice([] { return 21; });   // 42; compiler generates a version of call_twice for this lambda's type
```
Every lambda has its own unique type, so the compiler makes a separate copy of `call_twice` for each, and can inline
`f()` into it, so there's no function-call overhead. That's essential when the thing being measured costs 8 ns.
(This "templates for zero-cost abstraction" idea is what CRTP builds on in M6.)

#### 5.8.1 Walking through one call (added after your 4c question)
You never write `F` yourself. The compiler works it out from the argument ("template argument deduction"):
```cpp
template <class F>
double average_of(F f, int n) {
    double sum = 0;
    for (int i = 0; i < n; ++i) sum += f();
    return sum / n;
}

int counter = 0;
average_of([&] { return ++counter; }, 4);   // (1+2+3+4)/4 = 2.5
average_of([] { return 7.0; }, 10);         // 7.0, and this is a second, separate copy of average_of
```
What happens at the call `average_of([] { return 7.0; }, 10)`:
1. The lambda expression creates an object of a compiler-invented class (call it `__lambda_1`) whose `operator()` returns `7.0`.
2. The compiler matches `F f` against that object → `F = __lambda_1`.
3. It generates (instantiates) `average_of<__lambda_1>`, replacing `F` everywhere, and `f()` becomes a call to `__lambda_1::operator()`, which the compiler can see and inline.
4. At `-O2` the loop body ends up as just "add 7.0". No call, no pointer.

You can also write `F` explicitly (`average_of<SomeType>(...)`), but with lambdas you can't, since the type has no name you can write.

#### 5.8.2 A template body isn't checked until it's used
The compiler only fully compiles a template when something **instantiates** it, meaning it's called with real types.
Until then, mistakes and warnings inside the body (unused parameter, `-Wconversion`, type errors that depend
on `F`) **stay hidden**. So a template that "builds clean" but is never called proves almost nothing.
Always add one call right after writing a template, then build.

### 5.9 `constexpr` and digit separators
```cpp
constexpr int kIters = 10'000'000;   // compile-time constant; ' separates digits for readability (C++14)
```
`k` prefix = constant (Google style, common at trading firms).

### 5.10 `volatile` as a benchmark sink
The optimiser deletes work whose result is never used. A write to a `volatile` variable must happen, so the
value that feeds it must be computed:
```cpp
volatile std::uint64_t g_sink;

std::uint64_t acc = 0;
for (int i = 0; i < 1000; ++i) acc += i * i;
g_sink = acc;   // without this line, -O2 may remove the whole loop
```
`volatile` is **not** for threads (that's `std::atomic`, M2). Its only job here is "don't optimise this away".
Check: `objdump -d --no-show-raw-insn build/gcc-release/timing_bench | less`, search `/rdtsc`.

#### 5.10.1 Measured on this laptop (2026-12-07)
Same 100M-iteration arithmetic loop, timed with `rdtsc_start`/`rdtsc_end`, `-O2`, pinned to CPU 4:
```
no sink:   26 ticks           ← loop deleted: you timed two rdtsc's back to back
with sink: 124058740 ticks    ← loop actually ran (~42 ms)
```
**The rule ("as-if"):** the compiler may change your program in any way, as long as the *observable behaviour*
is the same. Observable = I/O (printing, files, syscalls) + reads/writes of `volatile` objects. An `acc` nobody
reads isn't observable, so computing it is wasted work and gets removed. Writing it to a `volatile` makes it observable.

**In our `ns_per_call` specifically:** `rdtsc()` is inline asm marked volatile, and `mono_ns()` lives in another
`.cpp`, so the compiler can't remove those calls even without the sink. The sink matters for anything the
compiler *can* see through, e.g. `ns_per_call(clk, [] { return std::uint64_t{42}; })` or timing your
ring buffer/pricer code later. Keep it as a habit.

**Why not make `acc` itself `volatile`?** Then *every* `acc += f()` must be a real load and store to memory,
which adds ~1 ns per iteration and distorts the measurement. A single volatile write at the end costs nothing
in the loop.

**What volatile is NOT:** not atomic, not a memory barrier, not for sharing between threads. That's
`std::atomic` (M2). Its real-world use is memory-mapped hardware registers (and benchmark sinks).

### 5.11 Casts, integer division, signed vs unsigned
```cpp
std::int64_t total_ns = 81'000'000;
int n = 10'000'000;

total_ns / n;                                   // 8    ← integer division, decimals thrown away
static_cast<double>(total_ns) / n;              // 8.1  ← convert first, then divide

std::uint64_t a = 5, b = 7;
a - b;                                          // 18446744073709551614, not -2: unsigned wraps around
static_cast<double>(a) - static_cast<double>(b);  // -2.0
```
- `static_cast<T>(x)` = "I mean to convert this". `-Wconversion` makes you write it for lossy conversions (e.g. `uint64_t → double`).
- Mixing `std::int64_t` and `std::uint64_t` in one expression converts the signed one to unsigned. Convert to `double` before subtracting values that could go negative.

### 5.12 `std::chrono` and sleeping
```cpp
#include <chrono>
#include <thread>

std::this_thread::sleep_for(std::chrono::seconds{2});
std::this_thread::sleep_for(std::chrono::milliseconds{250});

using namespace std::chrono_literals;   // enables literal suffixes
std::this_thread::sleep_for(2s);        // same as seconds{2}
```
`sleep_for` sleeps *at least* that long (the OS may wake you a bit late). Fine for 4d, since you measure the real
elapsed time anyway.

### 5.13 Things already in the file
| Syntax | Meaning |
|---|---|
| `#include "etf/timing.hpp"` vs `#include <cstdio>` | Quotes = our headers (searched next to the current file, then in `-I` dirs like `include/`); angle brackets = system/standard headers (only `-I` + system dirs) |
| `<sched.h>` vs `<cstdio>` | `.h` = C/POSIX header (no `std::`); `<cxxx>` = C++ wrapper of a C header (use `std::printf`) |
| `using namespace etf::timing;` | Lets you write `rdtsc()` instead of `etf::timing::rdtsc()`. OK in a `.cpp`, **never in a header** |
| `namespace { ... }` | Anonymous namespace: these names are private to this file (internal linkage) |
| `[[maybe_unused]]` | Attribute: "don't warn if this is unused". Placeholder only; remove when you use the thing |
| `(void)x;` | Explicitly discard `x` to silence "unused parameter". Placeholder only |
| `noexcept` (in `timing.hpp`) | Promise this function won't throw. Lets the compiler skip exception-handling code |

---

## 6. When you're stuck
1. Read the compiler error **from the first error**, not the last. Later errors are often caused by the first one.
2. Check the matching §5 section and the gotchas in `docs/m0-guide.md` → Step 4.
3. Still stuck after ~20 min on one thing → ask me. Say which sub-step and paste the error.

---

## 7. Log (grows as you work)
_Questions you asked, mistakes made, and results with machine settings. Add entries as you go._

| Date | Sub-step | Note |
|---|---|---|
| 2026-12-07 | — | Doc created. `timing_bench.cpp` reset to the skeleton (4a and 4b were written then reverted, so you write them). |
| 2026-12-07 | 4c | `ns_per_call` built clean but was never called → template body never compiled (§5.8.2). Returned ticks/call instead of ns: `clk` unused. Added §5.8.1 on how a call to a template works. |
| 2026-12-07 | 4c | Review: results printed as "ns" were ticks/call (`(void)clk;` silenced the warning instead of using `clk.ns_per_tick()`). Lesson: a `(void)x` that silences a warning on a *used-to-be-needed* value is a smell, so ask why it was a parameter. Added §5.10.1 sink demo (26 vs 124M ticks). |
| 2026-12-07 | 4c/4d | 4c fixed (rdtsc 7.2, lfence;rdtsc 10.5, rdtscp;lfence 14.4, clock_gettime 14.6 ns). 4d written by Claude (chrono/sleep_for new to user); drift -0.28 / -0.56 ppm (GCC / Clang), default EPP, turbo on. Note: `sleep_for` is in `std::this_thread`, durations in `std::chrono`. |
| 2026-12-07 | step 5 | EPP `performance` vs `balance_performance` (turbo on, AC, CPU 4): rdtsc 5.40 vs 7.54, lfence;rdtsc 8.06 vs 10.36, rdtscp;lfence 11.00 vs 14.15, clock_gettime 11.32 vs 14.58 ns. TSC 2.9184 GHz both; drift -0.52 / -0.57 ppm. ~1.3–1.4× gap = core clock (~4.8 vs ~3.5 GHz); rdtsc ≈ 26 core cycles either way. |
| 2026-12-07 | step 5 | `on --no-turbo`: rdtsc 10.95, lfence;rdtsc 16.42, rdtscp;lfence 22.47, clock_gettime 23.16 ns; drift -0.47 ppm. 2.03× slower than `on` = 4.9 / 2.4 GHz (P-core base 2.4 GHz is the cap with turbo off). |
