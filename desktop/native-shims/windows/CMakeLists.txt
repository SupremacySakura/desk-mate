cmake_minimum_required(VERSION 3.20)

# Match Rust `x86_64-pc-windows-msvc` default dynamic CRT (/MD / /MDd) so
# static libraries never trigger LNK2038 RuntimeLibrary mismatches.
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
    if(NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()
endif()

project(deskmate_windows_shim LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(DESKMATE_WIN_SHIM_REAL_BACKEND
    "Link real HostController static backend (36 non-UI .cpp + core + apps/common + libusb)" OFF)
option(DESKMATE_SHIM_BUILD_TEST "Build standalone C smoke test executable" ON)

set(DESKMATE_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." CACHE PATH "Repository root")
set(DESKMATE_LIBUSB_INCLUDE_DIR "C:/dm/deps/libusb-msvc/include" CACHE PATH "MSVC libusb include dir")
set(DESKMATE_LIBUSB_LIBRARY "C:/dm/deps/libusb-msvc/lib/libusb-1.0.lib" CACHE FILEPATH "MSVC libusb static library")
set(DESKMATE_DESKTOP_CORE_LIB "" CACHE FILEPATH "Prebuilt deskmate_desktop_core.lib (only used for poc_verify_win.exe)")

# Static library name must match `desktop/crates/deskmate-platform/build.rs`.
set(SHIM_SOURCES
    WindowsBackendShim.cpp
    WindowsBackendJson.cpp
    WindowsBackendCommands.cpp
)

add_library(deskmate_windows_shim STATIC ${SHIM_SOURCES})

target_include_directories(deskmate_windows_shim PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../../ffi/include
)
target_include_directories(deskmate_windows_shim PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

if(WIN32)
    target_compile_definitions(deskmate_windows_shim PRIVATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0A00
        WINVER=0x0A00
    )
    target_link_libraries(deskmate_windows_shim PUBLIC
        user32
        gdi32
        shcore
    )
endif()

if(MSVC)
    target_compile_options(deskmate_windows_shim PRIVATE /utf-8 /W4 /EHsc)
else()
    target_compile_options(deskmate_windows_shim PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(DESKMATE_WIN_SHIM_REAL_BACKEND)
    if(NOT WIN32)
        message(FATAL_ERROR "DESKMATE_WIN_SHIM_REAL_BACKEND=ON requires Windows")
    endif()

    set(CORE_SOURCES
        ${DESKMATE_REPO_ROOT}/core/src/lifecycle.cpp
        ${DESKMATE_REPO_ROOT}/core/src/message_stream.cpp
        ${DESKMATE_REPO_ROOT}/core/src/protocol.cpp
        ${DESKMATE_REPO_ROOT}/core/src/recovery.cpp
        ${DESKMATE_REPO_ROOT}/core/src/scheduler.cpp
        ${DESKMATE_REPO_ROOT}/core/src/session.cpp
        ${DESKMATE_REPO_ROOT}/core/src/host_session.cpp
        ${DESKMATE_REPO_ROOT}/core/src/device_session.cpp
        ${DESKMATE_REPO_ROOT}/core/src/lan_crypto.cpp
        ${DESKMATE_REPO_ROOT}/core/src/lan_policy.cpp
        ${DESKMATE_REPO_ROOT}/core/src/lan_fec.cpp
        ${DESKMATE_REPO_ROOT}/core/src/lan_transport.cpp
        ${DESKMATE_REPO_ROOT}/core/src/lan_video.cpp
    )
    add_library(deskmate_protocol STATIC ${CORE_SOURCES})
    target_include_directories(deskmate_protocol PUBLIC ${DESKMATE_REPO_ROOT}/core/include)
    if(MSVC)
        target_compile_options(deskmate_protocol PRIVATE /utf-8 /EHsc)
    endif()

    set(COMMON_SOURCES
        ${DESKMATE_REPO_ROOT}/apps/common/src/annex_b.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/aoa.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/clipboard_sync.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/connection_diagnostics.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/input_frames.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/lan_client_service.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/lan_host_service.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/lan_socket.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/performance_diagnostics.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/session_profile.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/update_crypto.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/update_json.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/update_manifest.cpp
        ${DESKMATE_REPO_ROOT}/apps/common/src/update_semver.cpp
    )
    add_library(deskmate_platform_common STATIC ${COMMON_SOURCES})
    target_include_directories(deskmate_platform_common PUBLIC
        ${DESKMATE_REPO_ROOT}/apps/common/include
        ${DESKMATE_REPO_ROOT}/core/include
    )
    if(MSVC)
        target_compile_options(deskmate_platform_common PRIVATE /utf-8 /EHsc)
    endif()

    # All 36 non-UI backend .cpp files (35 business + studio_ui_model.cpp).
    # Excludes main.cpp and all 11 studio_ui* D2D rendering files.
    set(WIN_BACKEND_SOURCES
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/aoa_links.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/audio_capture.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/capture_encoder.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/capture_encoder_common.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/capture_encoder_mft.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/color_convert.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/display_path_planner.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/display_topology.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/host_controller.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/host_controller_actions.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/host_controller_lan.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/host_controller_media.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/host_controller_usb.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/host_settings_persistence.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/host_state.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/input_injector.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/input_synthetic_planner.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/input_touch_sink.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/lan_link_transport.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/libusb_aoa.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/libusb_transport.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/monitor_layout.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/multi_finger_gesture.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/qr_encoder.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/studio_ui_model.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/touchbar_coordinator.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/touchbar_lyrics.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/touchbar_spectrum.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/trackpad_engine.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/updater.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/usb_onboarding.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/virtual_display.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/virtual_display_planner.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/virtual_mic.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/window_snapback.cpp
        ${DESKMATE_REPO_ROOT}/apps/windows-host/src/window_snapback_planner.cpp
    )

    add_library(deskmate_windows_backend STATIC ${WIN_BACKEND_SOURCES})
    target_include_directories(deskmate_windows_backend PUBLIC
        ${DESKMATE_REPO_ROOT}/core/include
        ${DESKMATE_REPO_ROOT}/apps/common/include
        ${DESKMATE_REPO_ROOT}/apps/windows-host/include
        ${DESKMATE_REPO_ROOT}/desktop-core/include
    )
    target_compile_definitions(deskmate_windows_backend PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
        _WIN32_WINNT=0x0A00 WINVER=0x0A00
    )
    if(EXISTS "${DESKMATE_LIBUSB_INCLUDE_DIR}/libusb-1.0/libusb.h" AND EXISTS "${DESKMATE_LIBUSB_LIBRARY}")
        target_include_directories(deskmate_windows_backend PUBLIC "${DESKMATE_LIBUSB_INCLUDE_DIR}")
        target_compile_definitions(deskmate_windows_backend PUBLIC DESKMATE_HAVE_LIBUSB=1)
        message(STATUS "Windows shim real backend: using MSVC libusb at ${DESKMATE_LIBUSB_LIBRARY}")
    else()
        message(FATAL_ERROR "MSVC libusb not found at ${DESKMATE_LIBUSB_LIBRARY}")
    endif()
    if(MSVC)
        target_compile_options(deskmate_windows_backend PRIVATE /utf-8 /EHsc)
    endif()

    target_compile_definitions(deskmate_windows_shim PUBLIC DESKMATE_WIN_SHIM_REAL_BACKEND=1)
    target_sources(deskmate_windows_shim PRIVATE WindowsHostStartup.cpp WindowsHostEvents.cpp)
    target_include_directories(deskmate_windows_shim PRIVATE
        ${DESKMATE_REPO_ROOT}/core/include
        ${DESKMATE_REPO_ROOT}/apps/common/include
        ${DESKMATE_REPO_ROOT}/apps/windows-host/include
        ${DESKMATE_REPO_ROOT}/desktop-core/include
    )
    # Intentionally DO NOT link deskmate_desktop_core into the shim staticlib;
    # Rust `deskmate-app` provides the single authoritative copy.
    target_link_libraries(deskmate_windows_shim PUBLIC
        deskmate_windows_backend
        deskmate_platform_common
        deskmate_protocol
        dwmapi
        d3d10 d3d11 dxgi windowsapp d3dcompiler dxguid
        mfplat mfreadwrite mfuuid wmcodecdspuuid
        shcore shell32 advapi32 wtsapi32 winmm avrt winhttp
        ws2_32 iphlpapi bcrypt ntdll userenv synchronization
        imm32 windowscodecs ole32 oleaut32 user32 gdi32
        setupapi cfgmgr32
    )
    if(EXISTS "${DESKMATE_LIBUSB_LIBRARY}")
        target_link_libraries(deskmate_windows_shim PUBLIC "${DESKMATE_LIBUSB_LIBRARY}")
    endif()
endif()

if(DESKMATE_SHIM_BUILD_TEST)
    add_executable(poc_verify_win
        poc_verify_win.c
    )
    target_link_libraries(poc_verify_win PRIVATE
        deskmate_windows_shim
    )
    if(DESKMATE_WIN_SHIM_REAL_BACKEND)
        if(NOT DESKMATE_DESKTOP_CORE_LIB OR NOT EXISTS "${DESKMATE_DESKTOP_CORE_LIB}")
            find_program(DESKMATE_CARGO NAMES cargo cargo.exe
                HINTS "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin")
            if(NOT DESKMATE_CARGO)
                message(FATAL_ERROR "DESKMATE_DESKTOP_CORE_LIB not set and cargo not found")
            endif()
            set(_dc_target "${CMAKE_BINARY_DIR}/desktop-core-target")
            set(DESKMATE_DESKTOP_CORE_LIB "${_dc_target}/release/deskmate_desktop_core.lib")
            add_custom_target(deskmate_desktop_core_poc_build ALL
                COMMAND "${DESKMATE_CARGO}" build --release
                    --manifest-path "${DESKMATE_REPO_ROOT}/desktop-core/Cargo.toml"
                    --target-dir "${_dc_target}"
                BYPRODUCTS "${DESKMATE_DESKTOP_CORE_LIB}"
                VERBATIM
            )
            add_dependencies(poc_verify_win deskmate_desktop_core_poc_build)
        endif()
        target_link_libraries(poc_verify_win PRIVATE "${DESKMATE_DESKTOP_CORE_LIB}")
    endif()
    if(MSVC)
        target_compile_options(poc_verify_win PRIVATE /utf-8 /W4)
    endif()
endif()
