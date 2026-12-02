file(GLOB_RECURSE EXCHANGE_FUZZ_SOURCES CONFIGURE_DEPENDS
     RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} *.fuzz.cpp)

add_custom_target(exchange_fuzz)

foreach(_source IN LISTS EXCHANGE_FUZZ_SOURCES)
    get_filename_component(_name ${_source} NAME_WE)
    set(_target fuzz_${_name})
    add_dependencies(exchange_fuzz ${_target})

    if(EXCHANGE_FUZZ_ENGINE STREQUAL "libFuzzer")
        add_executable(${_target} ${_source})
        target_compile_options(${_target} PRIVATE ${EXCHANGE_FUZZ_COVERAGE_FLAGS})
        target_link_options(${_target} PRIVATE ${EXCHANGE_FUZZ_DRIVER_FLAGS})
    else()
        add_executable(${_target} ${_source} replay_main.cpp)
    endif()

    target_include_directories(${_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${_target} PRIVATE exchange_engine::core
                                             exchange_engine::event fmt::fmt)
    set_target_properties(${_target} PROPERTIES UNITY_BUILD OFF)
    set_warnings(${_target})

    set(_corpus ${CMAKE_CURRENT_SOURCE_DIR}/corpus/${_name})
    if(IS_DIRECTORY ${_corpus})
        add_test(NAME fuzz_${_name}
                 COMMAND ${_target} -runs=0 ${_corpus})
        set_tests_properties(fuzz_${_name} PROPERTIES LABELS fuzz)
    endif()
endforeach()
