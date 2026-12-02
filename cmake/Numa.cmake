include_guard(GLOBAL)

# libnuma discovery for the arena's node-local pools (Linux only).
#
# arena::init(size, node) binds a pool to one NUMA node's local memory so hot
# allocations stay near the thread touching them. That path is compiled in only
# when this module finds libnuma; arena::init(size) alone remains available
# everywhere. Because arena.hpp itself includes <numa.h> and switches its
# declared surface on EXCHANGE_WITH_NUMA, both the include directory and the
# macro are part of foundation's PUBLIC interface — a consumer compiling against a
# NUMA-enabled foundation must see the same declarations foundation was built with.
#
# Enable with -D EXCHANGE_WITH_NUMA=ON (see ProjectOptions.cmake).
#
# exchange_engine::numa is always defined — an empty INTERFACE target when the
# option is off — so targets link it unconditionally and only their source
# lists need to test the option.

add_library(EXCHANGE_numa INTERFACE)
add_library(exchange_engine::numa ALIAS EXCHANGE_numa)

if(NOT EXCHANGE_WITH_NUMA)
    message(STATUS "NUMA support: OFF")
    return()
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR
            "EXCHANGE_WITH_NUMA is Linux-only (libnuma); "
            "target system is ${CMAKE_SYSTEM_NAME}.")
endif()

find_path(NUMA_INCLUDE_DIR NAMES numa.h)
find_library(NUMA_LIBRARY NAMES numa)
if(NOT NUMA_INCLUDE_DIR OR NOT NUMA_LIBRARY)
    message(FATAL_ERROR
            "EXCHANGE_WITH_NUMA=ON but libnuma was not found. "
            "Install it (Debian/Ubuntu: libnuma-dev, Fedora: numactl-devel) "
            "or configure with -DEXCHANGE_WITH_NUMA=OFF.")
endif()

target_include_directories(EXCHANGE_numa INTERFACE ${NUMA_INCLUDE_DIR})
target_link_libraries(EXCHANGE_numa INTERFACE ${NUMA_LIBRARY})
target_compile_definitions(EXCHANGE_numa INTERFACE EXCHANGE_WITH_NUMA)

message(STATUS "NUMA support: ON (${NUMA_LIBRARY})")
