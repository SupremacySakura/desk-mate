cmake_minimum_required(VERSION 3.20)

project(DeskMate LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Rust C ABI facade and Windows host sources carry UTF-8 string literals.
# MSVC otherwise assumes the system code page and mis-decodes them.
if(MSVC)
    add_compile_options(/utf-8)
endif()

option(DESKMATE_BUILD_WINDOWS_HOST "Build the Windows native host libraries and contracts" OFF)
option(DESKMATE_BUILD_PLATFORM_TESTS "Build Windows host contract tests" ON)

# enable_testing() must run before add_subdirectory() so add_test() inside
# apps/windows-host/tests reaches CTestTestfile.cmake.
if(DESKMATE_BUILD_PLATFORM_TESTS)
    enable_testing()
endif()

if(DESKMATE_BUILD_WINDOWS_HOST)
    add_subdirectory(apps/windows-host)
endif()
