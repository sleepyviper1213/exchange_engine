cmake_minimum_required(VERSION 3.30)

project(
    order_book
    VERSION 0.1.0
    LANGUAGES CXX)

include(cmake/ProjectOptions.cmake)
include(cmake/Dependencies.cmake)
include(cmake/ExportHeaders.cmake)
include(cmake/Coverage.cmake)
include(cmake/Packaging.cmake)
include(cmake/ExportHeaders.cmake)

add_subdirectory(configured_files)
add_subdirectory(src)

if(EXCHANGE_BUILD_BENCHMARKS)
    add_subdirectory(benchmark)
endif()

if(EXCHANGE_BUILD_TESTS OR EXCHANGE_BUILD_FUZZERS)
    enable_testing()
endif()

if(EXCHANGE_BUILD_TESTS)
    add_subdirectory(test)
endif()

if(EXCHANGE_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

if(PROJECT_IS_TOP_LEVEL)
    exchange_enable_packaging()
endif()
