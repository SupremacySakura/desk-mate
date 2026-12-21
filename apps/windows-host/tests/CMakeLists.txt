add_executable(deskmate-windows-contract-tests contract_tests.cpp)
target_sources(deskmate-windows-contract-tests PRIVATE
    ../src/color_convert.cpp
    ../src/display_path_planner.cpp
    ../src/capture_encoder.cpp
    ../src/capture_encoder_common.cpp
    ../src/capture_encoder_mft.cpp
    ../src/monitor_layout.cpp
    ../src/input_injector.cpp
    ../src/input_synthetic_planner.cpp
    ../src/input_touch_sink.cpp
    ../src/trackpad_engine.cpp
    ../src/updater.cpp
    ../src/virtual_mic.cpp
)
target_link_libraries(deskmate-windows-contract-tests PRIVATE
    deskmate_windows_link
)
add_test(NAME deskmate-windows-contract-tests COMMAND deskmate-windows-contract-tests)
