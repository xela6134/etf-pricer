# M0

## Step 1

- CMake makes **build instructions**, doesn't compile anything
- **Directory-wide**: Every target defined afterwards (top-to-bottom parsing), including third-party code like GoogleTest
    - Everything must agree (C++ standard, optimisation levels, etc)
    - `set(CMAKE_...)`, `add_library`, `add_executable`
- **Per-target**: Only the names target
    - `target_compile_options`, `target_include_directories`, etc
    - Anything specific for our own code

## Step 3

### About `rdstc()`

- Regular `rdtsc()` can be out of order because of parallel computing
- `__rdtsc()`: regular tick read
- `__rdtscp(&aux)`:
    - Returns time
    - `aux` is called `IA32_TSC_AUX`, bits `[31..12][11..0]` is `[NUMA node][CPU number]` is written

### C++ revision

- `explicit`: Prevents compiler from silently converting values
    - Only direct initialisations are allowed

e.g.
```cpp
print_distance(Distance(10.0)); // OK
Distance d(10.0);               // OK
print_distance(10.0);           // NOT OK
```

- `noexcept`: Guarantees to callers & compiler that no exception will come from function
    - Terminate program if exception is made
    - Use when:
        1. Exception is impossible
        2. Recovery is meaningless
    - Don't use when
        3. Allocating heap memory
        4. Calling library or third party code
        5. Exception is part of the design

- `#pragma once`: "Never read or paste this file more than once while compiling a single .cpp file."
    - Good to use for most header files
    - **DON'T** use when:
        1. Same header file can exist at two different inodes
        2. **X-macros**: When a header is intentionally meant to be expanded multiple times

        `msgs.def`
        ```cpp
        X(Add,    'A', 36)
        X(Cancel, 'X', 23)
        ```

        `msgs.cpp`
        ```cpp
        // 1. Generate Enum
        enum class Msg : char {
        #define X(name, code, size) name = code,    
        #include "msgs.def"                         // Add = 'A'
        #undef X                                    // Cancel = 'X'
        };

        /** Becomes:
        enum class Msg : char {
            Add = 'A',
            Cancel = 'X',
        };
        */

        // further #include "msgs.def" can be re-used again
        ```

### `timing.hpp`

- Goal: Measure `Tick -> Fair Value` latency. 
- `calibrate()`: Only way to make a TscClock type, since TscClock has a private constructor
- **Thread Migration**: OS sometimes moves thread to any other core at any given time
- Functions used
    - `__rdtsc()`: Regular tick
    - `__rdtscp(&aux)`: Waits for all previous instructions to finish first, then returns time
    - `_mm_lfence()`: Block later instructions from starting before the read

### `timing.cpp`

- Anonymous namespace: For helpers that are only used inside that one file. Still gives internal linkage

### Defining in header vs `.cpp` file

- In header
    1. Function declarations (signatures)
    2. Type definitions
        - `Class`, `struct`, `enum`, etc.
        - `Class` definition needs to be in header because C++ needs the class's exact byte layout at compile time to reserve in stack.
    3. Regular templates `<typename T>`
        - Templates cannot be compiled, should be dynamically made (generates zero machine code)
    4. Small hot-path functions we want inlined (e.g. `rdtsc()`)
    5. `constexpr` functions/variables
- In `.cpp`
    - Everything else
        - Cold code, big functions, etc
    - Non-regular templates
        - **Explicit Specialization**: Specialization for certain types, apart from the generic version
        ```cpp
        // 1. Primary template (stays in header)
        template <typename T>
        T max_val(T a, T b) {
            return (a > b) ? a : b;
        }

        // 2. Full specialization declaration (in header)
        template <>
        const char* max_val<const char*>(const char* a, const char* b);
        ```
        - **Explicit Instantiation**: Use the exact same generic template for this type, just compile it right now instead of waiting
        ```cpp
        // heavy_algo.cpp
        #include "heavy_algo.h"
        #include <algorithm>

        // Primary template definition hidden in .cpp
        template <typename T>
        void sort_buffer(T* data, int count) {
            std::sort(data, data + count);
        }

        // Explicit instantiations: force code generation into heavy_algo.o
        template void sort_buffer<int>(int*, int);
        template void sort_buffer<double>(double*, int);
        ```
    - Private helpers (e.g. with separate unnamed namespace, unallowed in header file)


### Drift check discovery

- Drift check showed −0.2 ppm. Two causes:
    1. **First read after `sleep_for` is slow** (0.5–9 µs, cold core after deep idle) → fixed with `sample_pair()` at both ends. Also why HFTs busy-poll instead of sleeping
    2. **NTP changes the speed of `CLOCK_MONOTONIC`**: it's computed from the TSC × a rate (`mult`) that NTP keeps adjusting. The TSC is never adjusted, so it's steady. vs `CLOCK_MONOTONIC_RAW` (not adjusted): 0.003 ppm
- Irrelevant for latency

## Step 4

- `[[maybe_unused]]`: Ignores flags like `-Wall -Wextra -Werror` from compiler error-ing because of unused variables
- `perror` steps
    1. Reads the current value of errno
    2. Translates that numeric error code into an operating-system error message
    3. Prints it to stderr followed by a newline.
    - Use `fprintf stderr` when we need more context about the code
- `volatile`: Every read and write of this variable must actually happen
    - `-O2` or `-O3` compiler may rewrite program however it likes as long as observable behaviour is the same

## M0 Quiz

- **P-core**: High performance physical core on a hybrid CPU (unlike E-core, efficiency core)
- **SMT (Simultaneous Multithreading)**: Hardware feature that splits one physical CPU core into two logical CPUs
    - **Why it exists**: Modern P-core can execute 6~8 micro-operations per cycle, but sometimes a thread stalls waiting on a cache miss or branch prediction, not utilising the CPU enough
    - HFTs often disable its sibling core or turn off SMT
- CPU 4 and CPU 5 are:
    - inside a single P-core
    - L1, L2 cache, TLB are shared
    - registers are separate
- **Lambda vs Function Pointer**
    - Lambda: Each lambda has its own type, so each compiler knows exactly what it is and pastes its body in the loop
    - Function Pointer: Only has function address, so it needs additional address hopping, adding extra latency
- TSan (Thread Sanitizer) and ASan (Address Sanitizer) needs to be on separate binaries, they overlap

