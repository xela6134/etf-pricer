# `CMakeLists.txt` from start to finish

## 0. Background you need first

**CMake is a program that writes build instructions; it doesn't compile anything itself.**
```
cmake --preset gcc-release       CONFIGURE: run CMakeLists.txt top to bottom, once -> write build.ninja
cmake --build build/gcc-release  BUILD:     Ninja runs the g++ commands in build.ninja (only for changed files)
```
The whole file exists to produce one `g++` command per `.cpp` file and one link command per binary. Keep that end goal in mind for every line.

**The file runs top to bottom, like a script.** Order matters. Some commands only affect targets defined *after* them.

**Every flag ends up on a compile command through one of two routes:**

| Route | Commands | Affects |
|---|---|---|
| **Directory-wide** (global) | `set(CMAKE_CXX_...)`, `add_compile_options`, `add_link_options` | Every target defined afterwards, including third-party code like GoogleTest |
| **Per-target** | `target_compile_options`, `target_include_directories`, `target_link_libraries` | Only the named target, plus whatever it passes on to targets that link it |

The rule of thumb is to use per-target commands for anything specific to your own code, and directory-wide ones only when *everything* must agree (the C++ standard, optimisation level, sanitizers).

---

## 1. Setup: lines 1–2

```cmake
cmake_minimum_required(VERSION 3.28)
project(etf_pricer LANGUAGES CXX)
```
- `cmake_minimum_required` refuses to run on older CMake **and** makes CMake behave the way 3.28 does. CMake keeps old behaviour for old projects through "policies"; this line opts into the modern versions. It must be the first line.
- `project` names the project and **finds the compiler**. That's when CMake checks that `g++`/`clang++` works and records what it found, so it must come before anything that adds targets. `LANGUAGES CXX` means only a C++ compiler is looked for.

---

## 2. Global language settings: lines 5–8 (directory-wide)

```cmake
set(CMAKE_CXX_STANDARD 17)            # -> adds -std=c++17
set(CMAKE_CXX_STANDARD_REQUIRED ON)   # error if the compiler can't do 17, rather than quietly using an older standard
set(CMAKE_CXX_EXTENSIONS OFF)         # c++17 instead of gnu++17
set(CMAKE_EXPORT_COMPILE_COMMANDS ON) # also write compile_commands.json
```
These are **variables that CMake reads** when a target is created: each new target takes its default standard from them. That's why they go before any `add_library`/`add_executable`.

> Fix your comment on line 7: `gnu++17` doesn't mean "only on Linux". It means "C++17 **plus GNU language extensions**" (variable-length arrays, `typeof`, zero-length arrays…), which are accepted on any OS. `OFF` keeps us to standard C++, so code that compiles with GCC also compiles with Clang and MSVC.

---

## 3. Build type and optimisation flags: lines 11–18 (directory-wide)

```cmake
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_FLAGS_DEBUG          "-O0 -g")
set(CMAKE_CXX_FLAGS_RELEASE        "-O2 -DNDEBUG -march=native")
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-O2 -g -DNDEBUG -march=native -fno-omit-frame-pointer")
```
- The preset passes `-DCMAKE_BUILD_TYPE=Release` (for example). Without a preset it's empty, so the `if` provides a default. `CACHE ... FORCE` saves that default into `CMakeCache.txt` so it shows up there and stays.
- CMake has a flag variable for each build type. When writing each compile command it uses the one matching `CMAKE_BUILD_TYPE` and **ignores the others**. Defining all three is like filling in a lookup table; only one row is used per build directory.

---

## 4. Sanitizers: lines 21–34 (directory-wide)

```cmake
set(ETF_SANITIZER "none" CACHE STRING "...")       # declare the option, default none
set_property(CACHE ETF_SANITIZER PROPERTY STRINGS none asan tsan)
if(ETF_SANITIZER STREQUAL "asan")
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
elseif(...) ...
```
- This is the same idea as the build type, but for an option **we made up**. The preset sets `ETF_SANITIZER=asan`; `set(... CACHE ...)` only provides a default and leaves an existing value alone.
- `add_compile_options`/`add_link_options` add flags to every target defined **after** this point. That's why it's directory-wide and placed above the targets: every file must be checked, and every executable must link the sanitizer runtime.

---

## 5. Warnings target: lines 37–45 (per-target)

```cmake
add_library(etf_warnings INTERFACE)
target_compile_options(etf_warnings INTERFACE -Wall ... -Werror)
```
This is the first **target**. An `INTERFACE` library has no source files and produces no output file. It's a **bundle of settings** that gets attached to whoever links it.

Every `target_*` command takes a **scope keyword**, which is the core idea of modern CMake:

| Keyword | Applies to the target itself? | Passed on to targets that link it? |
|---|---|---|
| `PRIVATE` | yes | no |
| `INTERFACE` | no | yes |
| `PUBLIC` | yes | yes |

`etf_warnings` has nothing of its own to compile, so it uses `INTERFACE`: "anyone who links me gets these flags".

Why it isn't directory-wide: GoogleTest will be added later, and its code doesn't compile cleanly under our `-Werror -Wconversion`. Per-target warnings keep the strict flags on our code only.

---

## 6. Core library: lines 48–52 (per-target)

```cmake
add_library(etf_core STATIC src/timing.cpp)                  # -> libetf_core.a
target_include_directories(etf_core PUBLIC include)          # -I include, for itself AND anyone linking it
target_link_libraries(etf_core PRIVATE etf_warnings)         # warnings for etf_core's .cpp files only
```
- `STATIC` builds `libetf_core.a`, an archive of `.o` files that is copied into each executable that links it.
- `PUBLIC include`: `timing.cpp` needs `#include <etf/timing.hpp>`, **and** so does any code that uses the library. Using `PUBLIC` means users never have to add `-I include` themselves.
- `target_link_libraries` does more than its name says. Besides linking, it **pulls in the linked target's `INTERFACE`/`PUBLIC` settings**. Linking `etf_warnings` here is how `etf_core`'s `.cpp` files get the warning flags. `PRIVATE` means "I need these, but they aren't part of my interface", so they aren't passed further.

---

## 7. Executable: lines 55–56 (per-target)

```cmake
add_executable(timing_bench bench/timing_bench.cpp)
target_link_libraries(timing_bench PRIVATE etf_core etf_warnings)
```
- Linking `etf_core` gives `timing_bench`:
  1. `libetf_core.a` on the link command
  2. `-I include` (because it's `PUBLIC` on `etf_core`)
  3. **not** the warnings (they're `PRIVATE` on `etf_core`)
- So `timing_bench` links `etf_warnings` itself. Every one of our targets will do this: apps, benches and tests.

---

## 8. Putting it together: where each flag in one command comes from

Configure with `gcc-asan` (`Debug` + `asan`). Ninja runs this for `bench/timing_bench.cpp`:
```
/usr/bin/g++
  -I/home/.../include                              <- section 6: etf_core PUBLIC include, inherited by linking etf_core
  -O0 -g                                           <- section 3: CMAKE_CXX_FLAGS_DEBUG (build type = Debug)
  -std=c++17                                       <- section 2: CMAKE_CXX_STANDARD 17 + EXTENSIONS OFF
  -fsanitize=address,undefined -fno-omit-frame-pointer  <- section 4: add_compile_options (ETF_SANITIZER=asan)
  -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror  <- section 5: etf_warnings INTERFACE, linked in section 7
  -c bench/timing_bench.cpp -o ...timing_bench.cpp.o
```
Link command:
```
/usr/bin/g++ -O0 -g -fsanitize=address,undefined   <- section 3 + section 4 (add_link_options)
  timing_bench.cpp.o libetf_core.a -o timing_bench  <- section 7: target_link_libraries(... etf_core)
```
Check it against the real thing: `grep timing_bench.cpp build/gcc-asan/compile_commands.json`.

## 9. How the file will grow (so the structure makes sense)

```
M1:  add_library(etf_core ...) gets protocol.cpp;  tests/ added -> enable_testing() + GoogleTest via FetchContent,
     add_executable(protocol_test ...) linking etf_core etf_warnings GTest::gtest_main
M2+: more bench executables, same two-line pattern as section 7
M3+: apps/ -> add_executable(feed_handler ...), add_executable(pricer ...), add_executable(simulator ...)
```
The top half (sections 1–5) stays as it is. Only the targets at the bottom grow.

---

## 10. Final recap: from CMake line to build command

These are the **real** commands Ninja runs for `gcc-release`, from `ninja -C build/gcc-release -t commands timing_bench`. `<src>` stands for the repo path; the `-MD -MT -MF` dependency-tracking flags are left out.

There are four build steps, in the order Ninja runs them:
```
① g++ -I<src>/include -O2 -DNDEBUG -march=native -std=c++17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror \
      -o CMakeFiles/etf_core.dir/src/timing.cpp.o -c <src>/src/timing.cpp                      # compile library source
② ar qc libetf_core.a CMakeFiles/etf_core.dir/src/timing.cpp.o && ranlib libetf_core.a        # bundle the .o files into a .a
③ g++ -I<src>/include -O2 -DNDEBUG -march=native -std=c++17 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror \
      -o CMakeFiles/timing_bench.dir/bench/timing_bench.cpp.o -c <src>/bench/timing_bench.cpp  # compile bench source
④ g++ -O2 -DNDEBUG -march=native CMakeFiles/timing_bench.dir/bench/timing_bench.cpp.o \
      -o timing_bench libetf_core.a                                                       # link the executable
```

### Which CMake line produces which part of which command

| CMake line | Produces | ① timing.cpp | ② ar | ③ timing_bench.cpp | ④ link |
|---|---|:-:|:-:|:-:|:-:|
| `project(... LANGUAGES CXX)` | finds `/usr/bin/g++` (from the preset's `CMAKE_CXX_COMPILER`) | ✔ | | ✔ | ✔ |
| `set(CMAKE_CXX_STANDARD 17)` + `EXTENSIONS OFF` | `-std=c++17` | ✔ | | ✔ | |
| `CMAKE_BUILD_TYPE` + `set(CMAKE_CXX_FLAGS_RELEASE ...)` | `-O2 -DNDEBUG -march=native` | ✔ | | ✔ | ✔ ¹ |
| `add_compile_options(-fsanitize=...)` (asan/tsan presets only) | `-fsanitize=...` | ✔ | | ✔ | |
| `add_link_options(-fsanitize=...)` (asan/tsan presets only) | `-fsanitize=...` | | | | ✔ |
| `add_library(etf_core STATIC src/timing.cpp)` | step ① exists; step ② exists (`ar`, `ranlib`) | ✔ | ✔ | | |
| `target_include_directories(etf_core PUBLIC include)` | `-I<src>/include` | ✔ (PUBLIC: itself) | | ✔ (PUBLIC: passed on) | |
| `target_link_libraries(etf_core PRIVATE etf_warnings)` | `-Wall ... -Werror` | ✔ | | | |
| `add_executable(timing_bench bench/timing_bench.cpp)` | step ③ exists; step ④ exists | | | ✔ | ✔ |
| `target_link_libraries(timing_bench PRIVATE etf_core ...)` | `libetf_core.a` on the link line, **and** `-I include` on ③ | | | ✔ | ✔ |
| `target_link_libraries(timing_bench PRIVATE ... etf_warnings)` | `-Wall ... -Werror` | | | ✔ | |
| `set(CMAKE_EXPORT_COMPILE_COMMANDS ON)` | no build step; writes ① and ③ to `compile_commands.json` | | | | |

¹ CMake also puts the build-type flags on the link line. `-O2` does nothing there; `-fsanitize=` on the link line is the flag that matters.

Things to notice:
- **② has no compiler flags.** `ar` just bundles the `.o` files into an archive. It doesn't compile or link anything.
- **④ has no `-std`, `-I` or `-W` flags.** Those only matter when turning source into object code; the linker just joins `.o` files and libraries.
- If `target_link_libraries(timing_bench ... etf_warnings)` were removed, ③ would lose `-Wall ... -Werror` and ① would keep them. That's what `PRIVATE` means.
- If `etf_core`'s include directory were `PRIVATE` instead of `PUBLIC`, ③ would lose `-I include` and fail to compile as soon as `timing_bench.cpp` includes `<etf/timing.hpp>`.

### What each preset changes

Only the parts set by cache variables differ. Everything that comes from targets stays the same:

| Preset | compiler (① ③ ④) | build-type flags (① ③ ④) | sanitizer flags (① ③ ④) |
|---|---|---|---|
| `gcc-debug` | `g++` | `-O0 -g` | — |
| `gcc-release` | `g++` | `-O2 -DNDEBUG -march=native` | — |
| `gcc-relwithdebinfo` | `g++` | `-O2 -g -DNDEBUG -march=native -fno-omit-frame-pointer` | — |
| `gcc-asan` | `g++` | `-O0 -g` | `-fsanitize=address,undefined` (+ `-fno-omit-frame-pointer` on ① ③) |
| `gcc-tsan` | `g++` | `-O0 -g` | `-fsanitize=thread` |
| `clang-release` | `clang++` | `-O2 -DNDEBUG -march=native` | — |

See it for any preset: `ninja -C build/<preset> -t commands timing_bench`
