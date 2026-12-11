cmake_minimum_required(VERSION 3.28)

# project name is etf_pricer
# only use C++ (no C, no Fortran, etc)
project(etf_pricer LANGUAGES CXX)

# directory-wide language standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)     # hard error if the compiler can't do C++17
set(CMAKE_CXX_EXTENSIONS OFF)           # OFF: -std=c++17, ON: -std=gnu++17 (C++17 and GNU extensions)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)   # write compile_commands.json

# Build type and optimisation flags
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

# Per-build-type flags. These replace CMake's defaults (Release defaults to -O3, which we don't want as a baseline).
set(CMAKE_CXX_FLAGS_DEBUG          "-O0 -g")                                          # debugger-friendly, asserts on
set(CMAKE_CXX_FLAGS_RELEASE        "-O2 -DNDEBUG -march=native")                      # what we benchmark
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-O2 -g -DNDEBUG -march=native -fno-omit-frame-pointer")  # Release + symbols + frame ptrs for perf call graphs

# Santizers (directory-wide) 
# These are mutually exclusive, and can be set via cmake -DETF_SANITIZER=asan|tsan|none
# asan: address sanitizer (memory errors): out-of-bounds, use-after-free, leaks, etc.
# tsan: thread sanitizer (data races): data races, deadlocks, etc.
# none: no sanitizer (default)
set(ETF_SANITIZER "none" CACHE STRING "Sanitizer: none | asan | tsan")
set_property(CACHE ETF_SANITIZER PROPERTY STRINGS none asan tsan)

if(ETF_SANITIZER STREQUAL "asan")
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)                              
elseif(ETF_SANITIZER STREQUAL "tsan")
    add_compile_options(-fsanitize=thread)
    add_link_options(-fsanitize=thread)
elseif(NOT ETF_SANITIZER STREQUAL "none")
    message(FATAL_ERROR "ETF_SANITIZER must be none, asan or tsan (got '${ETF_SANITIZER}')")  # catch typos at configure time
endif()

# Warnings (per-target)
# INTERFACE: no source files, doesn't produce output file
# just a bundle of settings that gets attached to any target that links it
add_library(etf_warnings INTERFACE)
target_compile_options(etf_warnings INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
    -Wshadow
    -Werror
)

# Core library (per-target)
add_library(etf_core STATIC                          # static lib shared by all apps/benches/tests
    src/timing.cpp
)
target_include_directories(etf_core PUBLIC include)  # -I include, for itself and any target that links it
target_link_libraries(etf_core PRIVATE etf_warnings) # warnings for etf_core's .cpp files only

# Executable (per-target)
add_executable(timing_bench bench/timing_bench.cpp)
target_link_libraries(timing_bench PRIVATE etf_core etf_warnings)

# M1: Enable testing (GoogleTest)

enable_testing()
find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(etf_tests
    tests/smoke_test.cpp
    tests/protocol_test.cpp
    tests/price_test.cpp
)
target_link_libraries(etf_tests PRIVATE
    etf_core
    etf_warnings
    GTest::gtest_main
)

gtest_discover_tests(etf_tests)

