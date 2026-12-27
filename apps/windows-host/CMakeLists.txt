cmake_minimum_required(VERSION 3.20)

project(deskmate_windows_host LANGUAGES CXX)

get_filename_component(DESKMATE_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(DESKMATE_CABI_DIR "${DESKMATE_REPO_ROOT}/rust/crates/deskmate-cabi")
include("${DESKMATE_CABI_DIR}/cpp/standalone.cmake")
deskmate_add_standalone_cabi("${DESKMATE_REPO_ROOT}")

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

target_compile_features(deskmate_windows_link PUBLIC cxx_std_20)
target_include_directories(deskmate_windows_link PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${DESKMATE_REPO_ROOT}/desktop-core/include"
    "${DESKMATE_CABI_DIR}/include"
    "${DESKMATE_CABI_DIR}/cpp/include"
)
target_link_libraries(deskmate_windows_link PUBLIC deskmate_standalone_cabi)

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

# Register the Windows host contract suite on every host platform so both
# MSVC CTest (with Win32 DXGI/MF/WASAPI libraries) and non-Windows builds run it.
if(DESKMATE_BUILD_PLATFORM_TESTS)
    add_subdirectory(tests)
endif()
