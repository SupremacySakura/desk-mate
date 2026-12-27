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

target_compile_definitions(deskmate-windows-contract-tests PRIVATE
    NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00
)
if(MSVC)
    target_compile_options(deskmate-windows-contract-tests PRIVATE /utf-8 /EHsc)
endif()
if(WIN32)
    target_link_libraries(deskmate-windows-contract-tests PRIVATE
        dwmapi d3d10 d3d11 dxgi windowsapp d3dcompiler dxguid
        mfplat mfreadwrite mfuuid wmcodecdspuuid
        shcore shell32 advapi32 wtsapi32 winmm avrt winhttp
        ws2_32 iphlpapi bcrypt ntdll userenv synchronization
        imm32 windowscodecs ole32 oleaut32 user32 gdi32
        setupapi cfgmgr32
    )
endif()
