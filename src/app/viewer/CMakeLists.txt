qt_standard_project_setup(REQUIRES 6.5)
qt_policy(SET QTP0004 NEW)

qt_add_executable(exchange_viewer
    main.cpp
    capture_player.cpp
    ladder_model.cpp
    market_watch_model.cpp
    symbol_replay.cpp)

qt_add_qml_module(exchange_viewer
    URI Exchange.Viewer
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/LadderPane.qml
        qml/CandleChart.qml
        qml/LadderRow.qml
        qml/MarketWatch.qml
        qml/QuoteBox.qml
        qml/StatsPanel.qml)

target_link_libraries(exchange_viewer
    PRIVATE
    exchange_engine::market_data
    Qt6::Quick
    Qt6::QuickControls2)

set_target_properties(exchange_viewer PROPERTIES UNITY_BUILD OFF)
if(MINGW)
	target_link_options(exchange_viewer PRIVATE -mwindows)
else()
	set_target_properties(exchange_viewer PROPERTIES WIN32_EXECUTABLE ON)
endif()

set_warnings(exchange_viewer)
enable_hardening(exchange_viewer)

exchange_install_runtime(exchange_viewer viewer)

qt_generate_deploy_qml_app_script(
    TARGET exchange_viewer
    OUTPUT_SCRIPT exchange_viewer_deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR)
install(SCRIPT ${exchange_viewer_deploy_script} COMPONENT viewer)

add_custom_target(package_viewer
    COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --config $<CONFIG>
        --component viewer --prefix ${CMAKE_BINARY_DIR}/package/viewer
    DEPENDS exchange_viewer
    VERBATIM)
