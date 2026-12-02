include_guard(GLOBAL)

if(NOT EXCHANGE_FUZZ_ENGINE STREQUAL "libFuzzer")
    return()
endif()

if(MSVC)
    set(EXCHANGE_FUZZ_COVERAGE_FLAGS
        /fsanitize-coverage=inline-8bit-counters
        /fsanitize-coverage=edge
        /fsanitize-coverage=trace-cmp
        /fsanitize-coverage=trace-div)
    set(EXCHANGE_FUZZ_DRIVER_FLAGS /fsanitize=fuzzer)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(EXCHANGE_FUZZ_COVERAGE_FLAGS -fsanitize=fuzzer-no-link)
    set(EXCHANGE_FUZZ_DRIVER_FLAGS -fsanitize=fuzzer)
else()
    message(
        FATAL_ERROR
            "EXCHANGE_FUZZ_ENGINE=libFuzzer needs Clang or MSVC; "
            "${CMAKE_CXX_COMPILER_ID} ships no libFuzzer runtime. "
            "EXCHANGE_FUZZ_ENGINE=replay still builds every harness.")
endif()

if(BUILD_SHARED_LIBS)
    message(
        WARNING
            "EXCHANGE_FUZZ_ENGINE=libFuzzer with BUILD_SHARED_LIBS=ON: "
            "coverage inside a Windows DLL does not reach the fuzzer.")
endif()

add_compile_options(${EXCHANGE_FUZZ_COVERAGE_FLAGS})

foreach(_config IN LISTS CMAKE_CONFIGURATION_TYPES CMAKE_BUILD_TYPE)
    string(TOUPPER "${_config}" _config)
    foreach(_lang C CXX)
        string(REGEX REPLACE "[/-]DNDEBUG" "" CMAKE_${_lang}_FLAGS_${_config}
                             "${CMAKE_${_lang}_FLAGS_${_config}}")
    endforeach()
endforeach()
unset(_config)
unset(_lang)

message(STATUS "fuzzing: libFuzzer, assertions kept in every configuration")
