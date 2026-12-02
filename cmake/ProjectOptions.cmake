include_guard(GLOBAL)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------

option(BUILD_SHARED_LIBS "Build the engine's modules as shared libraries" ON)
option(EXCHANGE_BUILD_TESTS "Build tests" ${PROJECT_IS_TOP_LEVEL})
option(EXCHANGE_BUILD_BENCHMARKS "Build benchmarks" ${PROJECT_IS_TOP_LEVEL})
option(EXCHANGE_BUILD_FUZZERS "Build the fuzz harnesses" ${PROJECT_IS_TOP_LEVEL})
set(EXCHANGE_FUZZ_ENGINE
    "replay"
    CACHE STRING "What drives the fuzz harnesses: replay | libFuzzer")
set_property(CACHE EXCHANGE_FUZZ_ENGINE PROPERTY STRINGS replay libFuzzer)
option(EXCHANGE_WITH_DPDK "Build the Linux DPDK kernel-bypass transport" OFF)
option(EXCHANGE_WITH_NUMA
       "Bind arena pools to NUMA-local memory via libnuma (Linux only)" OFF)
option(EXCHANGE_ENABLE_CCACHE
       "Use ccache as the compiler launcher when found" ${PROJECT_IS_TOP_LEVEL})
option(EXCHANGE_ENABLE_IPO
       "Enable IPO/LTO on the Release and RelWithDebInfo configurations"
       ${PROJECT_IS_TOP_LEVEL})
option(EXCHANGE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

option(EXCHANGE_ENABLE_PCH
       "Precompile the test suite's common headers when unity batching is off"
       ${PROJECT_IS_TOP_LEVEL})
option(EXCHANGE_ENABLE_UNITY_BUILD "Compile in unity batches" OFF)
option(EXCHANGE_ENABLE_COVERAGE "Instrument for coverage reporting" OFF)
option(EXCHANGE_ENABLE_STATIC_ANALYZERS "Run clang-tidy and cppcheck" OFF)
option(EXCHANGE_ENABLE_CLANG_TIDY "Run clang-tidy only" OFF)
option(EXCHANGE_ENABLE_CPPCHECK "Run cppcheck only" OFF)
option(EXCHANGE_WARN_UNSAFE_BUFFERS
    "Enable Clang -Wunsafe-buffer-usage (noisy; never promoted to error)"
    OFF)

# ON / fast    → enable with libc++ fast mode (recommended default)
#
# Hardening does NOT undefine NDEBUG. Release keeps assert() off; use
# libstdc++/libc++ lightweight checks instead. See ${CMAKE_CURRENT_LIST_DIR}/Hardening.cmake.
set(EXCHANGE_HARDENING
    "ON"
    CACHE STRING "Hardening level: OFF | ON | none | fast | extensive | debug")
set_property(
    CACHE EXCHANGE_HARDENING
    PROPERTY STRINGS
             OFF
             ON
             none
             fast
             extensive
             debug)

option(EXCHANGE_HARDENING_UBSAN_TRAP
       "Trap on undefined behaviour instead of continuing (Clang/GCC)" OFF)

set(EXCHANGE_SANITIZER
    "OFF"
    CACHE STRING "Which sanitizer configs to register (one or more, ';'-separated): Address | Thread | Undefined | Leak | Memory | HWAddress")

set_property(
    CACHE EXCHANGE_SANITIZER
    PROPERTY STRINGS
             OFF
             Address
             Thread
             Undefined
             Leak
             Memory
             HWAddress)
# ---------------------------------------------------------------------------
# Cross-option guards
# ---------------------------------------------------------------------------

if(EXCHANGE_ENABLE_UNITY_BUILD)
    if(EXCHANGE_ENABLE_COVERAGE)
        message(
            FATAL_ERROR
                "Misleading metrics when combining unity build and code coverage."
        )
    endif()
    if(NOT EXCHANGE_WARNINGS_AS_ERRORS)
        message(
            WARNING
                "Warnings as errors is important in unity build. A macro redefined in"
                " a subsequent source file could affect the compiled code drastically."
        )
    endif()

    if(CMAKE_GENERATOR MATCHES "^Visual Studio ([0-9]+)")
        if(CMAKE_MATCH_1 LESS 18)
            message(
                FATAL_ERROR
                    "EXCHANGE_ENABLE_UNITY_BUILD is not supported under the "
                    "${CMAKE_GENERATOR} generator: object-name disambiguation "
                    "is lost (MSB8027) and SKIP_UNITY_BUILD_INCLUSION sources "
                    "are dropped rather than compiled (LNK2019). Use a Ninja "
                    "preset or Visual Studio 18 2026.")
        endif()
    endif()

    set(CMAKE_UNITY_BUILD ON)
    set(CMAKE_UNITY_BUILD_MODE BATCH)
    set(CMAKE_UNITY_BUILD_BATCH_SIZE 8)
    message(STATUS "Unity build: enabled with batch size of 8.")
endif()

if(EXCHANGE_HARDENING_UBSAN_TRAP AND EXCHANGE_SANITIZER)
    message(
        WARNING
            "EXCHANGE_HARDENING_UBSAN_TRAP plus sanitizer configs both enable UBSan. "
            "Trap flags are suppressed under sanitizer configs.")
endif()

# ---------------------------------------------------------------------------
# Language / visibility / build type
# ---------------------------------------------------------------------------

if(PROJECT_IS_TOP_LEVEL
   AND NOT CMAKE_CONFIGURATION_TYPES
   AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE
        Release
        CACHE STRING "Build type" FORCE)
endif()

if(CMAKE_BUILD_TYPE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release
                                                 RelWithDebInfo MinSizeRel)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
    set(CMAKE_COLOR_DIAGNOSTICS ON)
endif()

# Prevent in-source builds
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(
        FATAL_ERROR
            "
        In-source builds are strictly prohibited!
        Please clear the generated files (e.g., CMakeCache.txt) and use an out-of-source build:
        cmake -S . -B build
    ")
endif()

if(WIN32)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_compile_definitions(NOMINMAX)
endif()

include(${CMAKE_CURRENT_LIST_DIR}/CCache.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/Linker.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/InterProceduralOptimisation.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/Sanitizers.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/Fuzzing.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/StaticAnalyzers.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/Warnings.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/Hardening.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/Malloc.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/Numa.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/Dpdk.cmake)