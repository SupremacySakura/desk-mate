cmake_minimum_required(VERSION 3.20)

project(deskmate_windows_host LANGUAGES CXX)

# Locate Cargo to build the shared Rust `desktop-core` static library.
find_program(DESKMATE_CARGO
    NAMES cargo cargo.exe
    HINTS
        "${CARGO}"
        "$ENV{USERPROFILE}/.cargo/bin"
        "$ENV{HOME}/.cargo/bin"
)
if(NOT DESKMATE_CARGO)
    message(FATAL_ERROR "cargo not found; install Rust via rustup or pass -DDESKMATE_CARGO=/path/to/cargo")
endif()

set(DESKMATE_DESKTOP_CORE_MANIFEST "${CMAKE_SOURCE_DIR}/desktop-core/Cargo.toml")
set(DESKMATE_DESKTOP_CORE_TARGET_DIR "${CMAKE_BINARY_DIR}/desktop-core-target")
if(MSVC)
    set(DESKMATE_DESKTOP_CORE_LIB "${DESKMATE_DESKTOP_CORE_TARGET_DIR}/release/deskmate_desktop_core.lib")
else()
    set(DESKMATE_DESKTOP_CORE_LIB "${DESKMATE_DESKTOP_CORE_TARGET_DIR}/release/libdeskmate_desktop_core.a")
endif()

add_custom_target(deskmate_desktop_core_build ALL
    COMMAND "${DESKMATE_CARGO}" build --release
        --manifest-path "${DESKMATE_DESKTOP_CORE_MANIFEST}"
        --target-dir "${DESKMATE_DESKTOP_CORE_TARGET_DIR}"
    BYPRODUCTS "${DESKMATE_DESKTOP_CORE_LIB}"
    COMMENT "Building desktop-core Rust static library"
    VERBATIM
)

add_library(deskmate_desktop_core STATIC IMPORTED GLOBAL)
set_target_properties(deskmate_desktop_core PROPERTIES
    IMPORTED_LOCATION "${DESKMATE_DESKTOP_CORE_LIB}"
)
add_dependencies(deskmate_desktop_core deskmate_desktop_core_build)

add_library(deskmate_windows_link STATIC
    src/aoa_links.cpp
    src/color_convert.cpp
    src/display_path_planner.cpp
    src/display_topology.cpp
    src/host_settings_persistence.cpp
    src/host_state.cpp
    src/lan_link_transport.cpp
    src/libusb_aoa.cpp
    src/libusb_transport.cpp
    src/multi_finger_gesture.cpp
    src/qr_encoder.cpp
    src/studio_ui_model.cpp
    src/usb_onboarding.cpp
    src/virtual_display.cpp
    src/virtual_display_planner.cpp
    src/window_snapback_planner.cpp
)

add_dependencies(deskmate_windows_link deskmate_desktop_core_build)

target_include_directories(deskmate_windows_link PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/desktop-core/include
)
target_link_libraries(deskmate_windows_link PUBLIC
    deskmate_platform_common
    deskmate_desktop_core
)
if(WIN32)
    target_link_libraries(deskmate_windows_link PUBLIC
        ws2_32
        userenv
        bcrypt
        ntdll
        advapi32
        synchronization
    )
endif()

target_compile_definitions(deskmate_windows_link PRIVATE
    NOMINMAX WIN32_LEAN_AND_MEAN
)
if(MSVC)
    target_compile_options(deskmate_windows_link PRIVATE /utf-8)
endif()

find_path(LIBUSB_INCLUDE_DIR NAMES libusb-1.0/libusb.h)
# Backward compatibility: if a caller manually passes
# -DLIBUSB_INCLUDE_DIR=.../include/libusb-1.0 (where libusb.h sits directly
# inside the directory), normalize to its parent include root so
# `#include <libusb-1.0/libusb.h>` resolves cleanly.
if(LIBUSB_INCLUDE_DIR
   AND NOT EXISTS "${LIBUSB_INCLUDE_DIR}/libusb-1.0/libusb.h"
   AND EXISTS "${LIBUSB_INCLUDE_DIR}/libusb.h")
    get_filename_component(_deskmate_libusb_parent "${LIBUSB_INCLUDE_DIR}" DIRECTORY)
    if(EXISTS "${_deskmate_libusb_parent}/libusb-1.0/libusb.h")
        set(LIBUSB_INCLUDE_DIR "${_deskmate_libusb_parent}")
    endif()
    unset(_deskmate_libusb_parent)
endif()
find_library(LIBUSB_LIBRARY NAMES libusb-1.0 usb-1.0)

if(LIBUSB_INCLUDE_DIR AND LIBUSB_LIBRARY)
    target_include_directories(deskmate_windows_link PUBLIC ${LIBUSB_INCLUDE_DIR})
    target_link_libraries(deskmate_windows_link PUBLIC ${LIBUSB_LIBRARY})
    target_compile_definitions(deskmate_windows_link PUBLIC DESKMATE_HAVE_LIBUSB=1)
else()
    message(WARNING "libusb-1.0 not found; the AOA link will build in stub mode")
endif()

if(WIN32)
    enable_language(RC)
    # DeskMateHost.rc keeps its Chinese version strings as UTF-8 and declares
    # `#pragma code_page(65001)`. MSVC's rc.exe honors that pragma, but llvm-rc
    # (what CMake falls back to when rc.exe is not on PATH, e.g. under
    # clang-cl + Ninja) defaults to code page 1252 and then rejects the file
    # with "Non-ASCII 8-bit codepoint can't be interpreted in the current
    # codepage".
    #
    # The flag must be spelled with an uppercase `/C`: CMake's internal
    # `cmake_llvm_rc` wrapper forwards compiler args through a filter that
    # strips lowercase `/c` (and `--codepage`) before invoking llvm-rc.
    get_filename_component(_deskmate_rc_name "${CMAKE_RC_COMPILER}" NAME_WE)
    if(_deskmate_rc_name STREQUAL "llvm-rc" AND NOT CMAKE_RC_FLAGS MATCHES "/C[ \t]+65001")
        string(APPEND CMAKE_RC_FLAGS " /C 65001")
    endif()
    add_executable(DeskMateHost WIN32
        src/main.cpp
        src/audio_capture.cpp
        src/virtual_mic.cpp
        src/capture_encoder.cpp
        src/capture_encoder_common.cpp
        src/capture_encoder_mft.cpp
        src/monitor_layout.cpp
        src/host_controller.cpp
        src/host_controller_lan.cpp
        src/host_controller_usb.cpp
        src/host_controller_media.cpp
        src/host_controller_actions.cpp
        src/input_injector.cpp
        src/input_synthetic_planner.cpp
        src/input_touch_sink.cpp
        src/touchbar_coordinator.cpp
        src/touchbar_lyrics.cpp
        src/touchbar_spectrum.cpp
        src/trackpad_engine.cpp
        src/window_snapback.cpp
        src/studio_ui.cpp
        src/studio_ui_glyph.cpp
        src/studio_ui_glyph_data.cpp
        src/studio_ui_primitives.cpp
        src/studio_ui_overview.cpp
        src/studio_ui_devices.cpp
        src/studio_ui_settings.cpp
        src/studio_ui_popover.cpp
        src/studio_ui_popup_menu.cpp
        src/studio_ui_perf.cpp
        src/updater.cpp
        resources/DeskMateHost.rc
    )
    target_include_directories(DeskMateHost PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/resources
    )
    target_link_libraries(DeskMateHost PRIVATE
        deskmate_windows_link
        d2d1
        dwrite
        dwmapi
        # ID3D10Multithread (capture_encoder.cpp) resolves its IID from d3d10.lib.
        d3d10
        d3d11
        dxgi
        windowsapp
        d3dcompiler
        dxguid
        mfplat
        mfreadwrite
        mfuuid
        wmcodecdspuuid
        shcore
        shell32
        advapi32
        wtsapi32
        winmm
        avrt
        winhttp
        setupapi
        cfgmgr32
        imm32
        windowscodecs
        ole32
        oleaut32
        user32
        gdi32
    )
    target_compile_definitions(DeskMateHost PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
        # DXGI Desktop Duplication, Media Foundation, DirectWrite and
        # SetProcessDpiAwarenessContext all need the Windows 10 SDK surface.
        _WIN32_WINNT=0x0A00 WINVER=0x0A00
    )
    if(MSVC)
        target_compile_options(DeskMateHost PRIVATE /utf-8)
    endif()
    set_target_properties(DeskMateHost PROPERTIES OUTPUT_NAME "桌伴副屏")
endif()

# deskmate-windows-contract-tests compiles the non-Win32 mockable
# HostController harness and omits Win32 system libraries (D2D/DXGI/MF/WASAPI),
# so native WIN32/MSVC builds run apps/common/tests via CTest while macOS and
# Linux builds also register and run this suite.
if(DESKMATE_BUILD_PLATFORM_TESTS AND NOT WIN32)
    add_subdirectory(tests)
endif()
