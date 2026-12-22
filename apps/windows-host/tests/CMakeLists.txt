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
    ../src/audio_capture.cpp
    ../src/host_controller.cpp
    ../src/host_controller_lan.cpp
    ../src/host_controller_usb.cpp
    ../src/host_controller_media.cpp
    ../src/host_controller_actions.cpp
    ../src/touchbar_coordinator.cpp
    ../src/touchbar_lyrics.cpp
    ../src/touchbar_spectrum.cpp
    ../src/window_snapback.cpp
)
target_link_libraries(deskmate-windows-contract-tests PRIVATE
    deskmate_windows_link
)
add_test(NAME deskmate-windows-contract-tests COMMAND deskmate-windows-contract-tests)
