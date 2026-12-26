cmake_minimum_required(VERSION 3.20)

project(DeskMate LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# core/ and apps/common/ carry UTF-8 Chinese string literals (update manifest
# errors, host UI copy). MSVC otherwise assumes the system code page and
# mis-decodes them, so pin the source and execution charset to UTF-8 for every
# target in the tree.
if(MSVC)
    add_compile_options(/utf-8)
endif()

add_library(deskmate_protocol STATIC
    core/src/lifecycle.cpp
    core/src/message_stream.cpp
    core/src/protocol.cpp
    core/src/recovery.cpp
    core/src/scheduler.cpp
    core/src/session.cpp
    core/src/host_session.cpp
    core/src/device_session.cpp
    core/src/lan_crypto.cpp
    core/src/lan_policy.cpp
    core/src/lan_fec.cpp
    core/src/lan_transport.cpp
    core/src/lan_video.cpp
)

target_include_directories(deskmate_protocol PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/core/include
)

add_subdirectory(apps/common)

option(DESKMATE_BUILD_WINDOWS_HOST "Build the Windows native host libraries and contracts" OFF)
option(DESKMATE_BUILD_ANDROID_CLIENT "Build the Android client native library" OFF)
option(DESKMATE_BUILD_PLATFORM_TESTS "Build cross-platform contract tests" ON)

# Without enable_testing() before add_subdirectory(), add_test() calls inside
# apps/windows-host/tests and apps/common/tests never reach CTestTestfile.cmake,
# so `ctest` silently omits them or reports "No tests were found!!!" while
# exiting 0.
if(DESKMATE_BUILD_PLATFORM_TESTS AND NOT ANDROID)
    enable_testing()
endif()

# The link/session library also builds on macOS and Linux so the AOA pump,
# multi-device routing and 12 KiB fragment policy stay testable without a
# Windows toolchain. The production GPUI executable uses the Windows shim
# and apps/windows-host/build-portable.ps1.
if(DESKMATE_BUILD_WINDOWS_HOST)
    add_subdirectory(apps/windows-host)
endif()

if(DESKMATE_BUILD_ANDROID_CLIENT AND ANDROID)
    add_subdirectory(apps/android-client/app/src/main/cpp)
endif()

if(DESKMATE_BUILD_PLATFORM_TESTS AND NOT ANDROID)
    add_subdirectory(apps/common/tests)
endif()
