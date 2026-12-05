# CMake notes: sanitizers, `if`, cache variables, build types

## 1. What are ASan and TSan?

Sanitizers are checks that the compiler builds into your program. They catch bugs **while the program runs**, which tests and code review often miss.

| | Flag | Catches | Cost |
|---|---|---|---|
| **ASan** (AddressSanitizer) | `-fsanitize=address` | Out-of-bounds reads/writes, use-after-free, double free, leaks | ~2× slower, ~3× memory |
| **UBSan** (UndefinedBehaviorSanitizer) | `-fsanitize=undefined` | Signed overflow, misaligned access (e.g. `reinterpret_cast` on packet bytes, M1), bad shifts, null deref | Small |
| **TSan** (ThreadSanitizer) | `-fsanitize=thread` | **Data races**: two threads touch the same memory, at least one writes, and nothing orders them (e.g. a missing `memory_order_release`, M2) | 5–15× slower, 5–10× memory |

How they work: the compiler adds a check around every memory access, and a runtime library linked into the program keeps "shadow memory" that records the state of each byte. ASan records whether a byte is valid to touch; TSan records which thread last touched it and when.

- ASan and TSan **can't go in the same binary**, because both reserve the same address ranges for their shadow memory. That's why there are two separate builds.
- Use them for tests, never for benchmarks: the numbers would be meaningless.
- Why it matters here: x86 hides most memory-ordering bugs (see machine-notes M2). TSan is how you find them on this laptop.

Example: this compiles cleanly, then ASan aborts at runtime with `heap-buffer-overflow` and the exact line number:
```cpp
std::vector<int> v(4);
return v.data()[4];   // reads one past the end
```

## 2. `if()` / `elseif()` in CMake

`CMakeLists.txt` isn't a config file. It's a **script** in CMake's own language, with variables, `if`, loops and functions. CMake runs it once, at **configure** time (`cmake --preset …` / `cmake -B build`), and produces a `build.ninja` file. After that, Ninja does the compiling and CMake isn't involved.

```cmake
if(ETF_SANITIZER STREQUAL "asan")   # string comparison
  ...
elseif(...)
endif()
```

So `if` means "decide which flags go into `build.ninja`". It runs **once per build directory**, not each time you compile.

## 3. What is the cache variable `ETF_SANITIZER`, and why the `if`?

CMake has two kinds of variables:
- **Normal** (`set(X 1)`): exists only while the script runs and is forgotten afterwards.
- **Cache** (`set(X value CACHE STRING "doc")`): saved in `build/<preset>/CMakeCache.txt` and **persists** between runs. You can set it from outside with `-DX=value`, or from a preset's `cacheVariables`. `set(... CACHE ...)` only gives the *default*; it won't overwrite a value the user already set.

That makes a cache variable a **user-facing option**: one `CMakeLists.txt`, many configurations.

```bash
cmake -B build/asan -DETF_SANITIZER=asan    # same as the gcc-asan preset
```

The `if/elseif` turns that one value into the right compile and link flags:

```
ETF_SANITIZER = none  ->  no extra flags
              = asan  ->  -fsanitize=address,undefined  (compile + link)
              = tsan  ->  -fsanitize=thread              (compile + link)
              = typo  ->  FATAL_ERROR at configure time
```

Without it you'd have to type the flags yourself on every configure, and keep the compile and link flags in sync by hand. Forgetting the link flag gives `undefined reference to __asan_…`.

## 4. Build types and flags, versus a plain `cmake -B build`

`CMAKE_BUILD_TYPE` picks which set of flags is added to every compile command:

```
final command = g++  CMAKE_CXX_FLAGS  CMAKE_CXX_FLAGS_<BUILD_TYPE>  target flags (warnings, -std=c++17, -I...)
```

| Build type | Our flags | Use for |
|---|---|---|
| `Debug` | `-O0 -g` | gdb, sanitizers. Asserts are on. |
| `Release` | `-O2 -DNDEBUG -march=native` | Benchmarks |
| `RelWithDebInfo` | `-O2 -g -DNDEBUG -march=native -fno-omit-frame-pointer` | `perf record` / `perf annotate`: fast code that still has symbols |

- `-O0` vs `-O2`: with no optimisation, every variable lives in memory and nothing is inlined. Fine for stepping through in gdb, useless for timing.
- `-DNDEBUG` turns `assert()` off.
- `-march=native` lets the compiler use this CPU's AVX2, BMI2 and so on. The binary may then crash on an older CPU.
- `-g` adds debug symbols. It doesn't change the generated code.
- `-fno-omit-frame-pointer` keeps a CPU register free so `perf` can walk the call stack.

**A plain `cmake -B build`**, with no preset and no `-D`:
- `CMAKE_BUILD_TYPE` is empty, so normally you'd get **no optimisation flags at all**: an unoptimised build that looks like a release build. A classic trap. Our `if(NOT CMAKE_BUILD_TYPE)` block sets it to `RelWithDebInfo` instead.
- `ETF_SANITIZER` falls back to its default, `none`.
- The compiler is whatever `c++` points to (GCC here).

A preset is just a saved list of those `-D` options plus a build directory:
```bash
cmake --preset gcc-asan
# is the same as
cmake -B build/gcc-asan -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Debug -DETF_SANITIZER=asan
```
Each preset has its own build directory, so you can keep all of them side by side and switch without rebuilding everything.

To see the exact command for any file, look in `build/<preset>/compile_commands.json`, or run `cmake --build build/<preset> -v`.

---

## 5. How sanitizers work inside

There are two parts, both added by the `-fsanitize=` flag.

**A. When compiling: the compiler adds extra checks to your code.**
Before every load and store, the compiler adds a check. For ASan, a write `*p = 42;` effectively becomes:
```cpp
shadow = *((p >> 3) + kShadowOffset);   // 1 shadow byte describes 8 real bytes
if (shadow != 0 && bad(p, shadow))      // 0 = all 8 bytes OK to touch
    __asan_report_store4(p);            // print the report and abort
*p = 42;
```
- **ASan:** the runtime replaces `malloc`/`free`. It puts "poisoned" gaps (red zones) around every allocation and keeps freed memory poisoned for a while (quarantine). Touching a red zone gives `heap-buffer-overflow`. Touching quarantined memory gives `heap-use-after-free`.
- **UBSan:** adds checks at specific operations, e.g. `a + b` on `int` checks for overflow and `x << n` checks the shift range. It prints `runtime error: …`.
- **TSan:** every access calls the runtime with the address, the thread and that thread's **vector clock** (a counter per thread, used to work out which events happened before which). Atomics, mutexes and thread start/join pass these clocks between threads, recording which accesses are ordered. If two accesses to the same address come from different threads, at least one is a write, and neither is ordered before the other, TSan prints `WARNING: ThreadSanitizer: data race` with **both** stack traces.

**B. When linking: a runtime library is linked in.**
This library holds the shadow memory, the `malloc` replacement and the report printer. Running `ldd` on our builds shows them:
```
build/gcc-asan/timing_bench -> /lib/x86_64-linux-gnu/libasan.so.8, libubsan.so.1
build/gcc-tsan/timing_bench -> /lib/x86_64-linux-gnu/libtsan.so.2
```
These libraries come with GCC. That's why `-fsanitize=` must go on the **link** command too.

**When do they run?** Only when you run a binary built with them. Nothing is checked while compiling; the compiler only adds the checks. In practice:
- **Locally:** when you run tests or the ring buffer stress test from `build/gcc-asan` / `build/gcc-tsan`.
- **In CI (at SIG / any C++ shop):** every merge request builds the sanitizer variants and runs the test suite under them. A sanitizer report fails the build.
- **Never in prod or benchmarks:** they make the program 2–15× slower and use a lot more memory.

A check only fires for code that actually runs. A race in a branch your test never takes stays invisible, so the stress tests have to exercise the paths you care about.

## 6. From start to finish: from a preset to a sanitizer binary

```
cmake --preset gcc-asan
 │ 1. CMakePresets.json: gcc-asan inherits gcc, which inherits base
 │    -> generator Ninja, binaryDir build/gcc-asan,
 │       -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Debug -DETF_SANITIZER=asan
 │ 2. CMake writes those into build/gcc-asan/CMakeCache.txt
 │       (contains: ETF_SANITIZER:STRING=asan)
 │ 3. CMake runs CMakeLists.txt from top to bottom:
 │       set(ETF_SANITIZER "none" CACHE ...)    -> already in the cache, so it stays "asan"
 │       if(ETF_SANITIZER STREQUAL "asan")      -> true
 │         add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
 │         add_link_options(-fsanitize=address,undefined)
 │       (both apply to every target defined AFTER this point in this directory
 │        and its subdirectories, which is why the block sits above add_library/add_executable)
 │ 4. CMake writes build/gcc-asan/build.ninja with the full g++ commands
 ▼
cmake --build build/gcc-asan        (runs Ninja)
 │ 5. g++ -O0 -g -std=c++17 -fsanitize=address,undefined ... -c timing.cpp       -> instrumented .o
 │ 6. ar -> libetf_core.a
 │ 7. g++ ... -fsanitize=address,undefined timing_bench.o libetf_core.a -o timing_bench
 │         -> links libasan + libubsan
 ▼
./build/gcc-asan/timing_bench       <- this is when the checks actually run
```

Where everything ends up (one self-contained folder per preset):
```
build/gcc-asan/
  CMakeCache.txt          saved option values (ETF_SANITIZER, BUILD_TYPE, compiler)
  build.ninja             generated build commands
  compile_commands.json   the same commands, for clangd
  libetf_core.a           instrumented library
  timing_bench            instrumented executable
build/gcc-tsan/            same layout, built with -fsanitize=thread
build/gcc-release/         same layout, no sanitizer flags
```
The same source file gets compiled once per preset into different folders, and nothing is shared between them. That's why the ASan, TSan and release builds never get mixed up.

Check it yourself:
```bash
grep ETF_SANITIZER build/gcc-asan/CMakeCache.txt
cmake --build build/gcc-asan --clean-first -v   # rebuild and print the real commands
ldd build/gcc-asan/timing_bench | grep san
```
