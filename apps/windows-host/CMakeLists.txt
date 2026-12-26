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

# deskmate-windows-contract-tests compiles the non-Win32 mockable
# HostController harness and omits Win32 system libraries (DXGI/MF/WASAPI),
# so native WIN32/MSVC builds run apps/common/tests via CTest while macOS and
# Linux builds also register and run this suite.
if(DESKMATE_BUILD_PLATFORM_TESTS AND NOT WIN32)
    add_subdirectory(tests)
endif()
