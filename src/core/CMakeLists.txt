add_library(
    core
    scaled/decimal.cpp
    scaled/fixed_point.cpp

    simd/ladder.cpp
    simd/target.cpp
)

add_library(exchange_engine::core ALIAS core)

target_include_directories(
    core
    PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(
    core
    PUBLIC
    exchange_engine::foundation
    PRIVATE
    hwy::hwy
)

set_source_files_properties(simd/ladder.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

generate_module_export_header(core)
enable_coverage(core)
set_warnings(core)
enable_hardening(core)
