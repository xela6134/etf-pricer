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
    1. Public API
    2. Type definitions
        - `Class`, `struct`, `enum`, etc.
    3. Templates
        - Templates cannot be compiled, should be dynamically made
    4. Small hot-path functions we want inlined (e.g. `rdtsc()`)
    5. `constexpr` functions/variables
- In `.cpp`
    - Everything else
        - Cold code, big functions, etc
    - Private helpers (e.g. with separate unnamed namespace, unallowed in header file)
