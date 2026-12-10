add_subdirectory(foundation)
add_subdirectory(core)
add_subdirectory(transport)
add_subdirectory(orders)
add_subdirectory(order_book)
add_subdirectory(execution)
add_subdirectory(event)
add_subdirectory(symbol)
add_subdirectory(venue)
add_subdirectory(market_data)
add_subdirectory(risk_management)
add_subdirectory(simulation)
add_subdirectory(strategy)
add_subdirectory(session)
add_subdirectory(app)

if(EXCHANGE_ENABLE_PCH AND NOT EXCHANGE_ENABLE_UNITY_BUILD AND NOT CMAKE_CXX_CLANG_TIDY)
    set(_exchange_pch_std
        <algorithm> <array> <atomic> <chrono> <cstddef> <cstdint> <functional>
        <memory> <optional> <span> <string> <string_view> <utility> <vector>
        <fmt/format.h> <magic_enum/magic_enum.hpp>)

    foreach(_module foundation orders order_book execution event symbol venue
                    market_data risk_management simulation strategy session)
        if(NOT TARGET ${_module})
            continue()
        endif()
        set(_headers ${_exchange_pch_std})
        if(NOT _module STREQUAL "foundation")
            list(APPEND _headers <mp-units/framework.h>)
        endif()
        target_precompile_headers(${_module} PRIVATE ${_headers})
        if(CMAKE_CXX_COMPILER_LAUNCHER)
            set_target_properties(${_module} PROPERTIES CXX_COMPILER_LAUNCHER
                "${CMAKE_COMMAND};-E;env;CCACHE_SLOPPINESS=pch_defines,time_macros;${CMAKE_CXX_COMPILER_LAUNCHER}")
        endif()
    endforeach()
endif()
