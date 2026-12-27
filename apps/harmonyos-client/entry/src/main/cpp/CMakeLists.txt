cmake_minimum_required(VERSION 3.5.0)

project(deskmate_device)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(DESKMATE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../..")

if(NOT DEFINED DESKMATE_OHOS_RUST_ARCHIVE OR DESKMATE_OHOS_RUST_ARCHIVE STREQUAL "")
    if(DEFINED ENV{DESKMATE_OHOS_RUST_ARCHIVE} AND NOT "$ENV{DESKMATE_OHOS_RUST_ARCHIVE}" STREQUAL "")
        set(DESKMATE_OHOS_RUST_ARCHIVE "$ENV{DESKMATE_OHOS_RUST_ARCHIVE}")
    else()
        set(DESKMATE_OHOS_RUST_ARCHIVE
            "${DESKMATE_ROOT}/rust/target/aarch64-unknown-linux-ohos/release/libdeskmate_ohos_ffi.a")
    endif()
endif()
if(NOT EXISTS "${DESKMATE_OHOS_RUST_ARCHIVE}")
    message(FATAL_ERROR
        "DeskMate OHOS Rust archive not found: ${DESKMATE_OHOS_RUST_ARCHIVE}\n"
        "Build it first with: bash scripts/build-mobile-rust.sh --target ohos --profile release --check")
endif()

add_library(deskmate_device SHARED
    napi_init.cpp
)

target_include_directories(deskmate_device PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    "${DESKMATE_ROOT}/rust/crates/deskmate-mobile-core/include"
    "${DESKMATE_ROOT}/rust/crates/deskmate-ohos-ffi/include"
)

target_compile_options(deskmate_device PRIVATE -pthread -fexceptions -fno-rtti)

target_link_options(deskmate_device PRIVATE "-Wl,-z,max-page-size=16384")

target_link_libraries(deskmate_device PUBLIC
    "${DESKMATE_OHOS_RUST_ARCHIVE}"
    libace_napi.z.so
    libace_ndk.z.so
    libhilog_ndk.z.so
    libnative_media_vdec.so
    libnative_media_core.so
    libnative_media_codecbase.so
    libnative_window.so
    libohaudio.so
    m
    dl
    pthread
)
