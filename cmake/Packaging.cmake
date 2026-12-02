include_guard(GLOBAL)

include(GNUInstallDirs)

function(exchange_install_runtime target component)
    install(TARGETS ${target}
        RUNTIME_DEPENDENCY_SET ${target}_runtime
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT ${component})

    get_filename_component(_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set(_vcpkg_bin "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")

    install(RUNTIME_DEPENDENCY_SET ${target}_runtime
        COMPONENT ${component}
        DESTINATION ${CMAKE_INSTALL_BINDIR}
        DIRECTORIES
            $<TARGET_FILE_DIR:${target}>
            ${_compiler_dir}
            $<IF:$<CONFIG:Debug>,${_vcpkg_bin}/debug/bin,${_vcpkg_bin}/bin>
        PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
        POST_EXCLUDE_REGEXES "[Ww]indows[/\\][Ss]ystem32")
endfunction()

function(exchange_enable_packaging)
    set(CPACK_PACKAGE_NAME exchange_engine)
    set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
    set(CPACK_GENERATOR ZIP)
    set(CPACK_COMPONENTS_ALL tool)
    set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
    set(CPACK_PACKAGE_FILE_NAME
        exchange_engine-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR})
    include(CPack)
endfunction()
