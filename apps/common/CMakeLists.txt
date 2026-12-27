cmake_minimum_required(VERSION 3.20)

project(deskmate_platform_common LANGUAGES CXX)

add_library(deskmate_platform_common STATIC
    src/annex_b.cpp
    src/aoa.cpp
    src/aoa_hid.cpp
    src/clipboard_sync.cpp
    src/connection_diagnostics.cpp
    src/input_frames.cpp
    src/input_share.cpp
    src/lan_client_service.cpp
    src/lan_host_service.cpp
    src/lan_socket.cpp
    src/performance_diagnostics.cpp
    src/session_profile.cpp
    src/update_crypto.cpp
    src/update_json.cpp
    src/update_manifest.cpp
    src/update_semver.cpp
)

target_compile_features(deskmate_platform_common PUBLIC cxx_std_20)
target_include_directories(deskmate_platform_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(deskmate_platform_common PUBLIC deskmate_protocol)

if(WIN32)
    target_link_libraries(deskmate_platform_common PUBLIC
        ws2_32
        iphlpapi
        bcrypt
        advapi32
    )
elseif(APPLE)
    target_link_libraries(deskmate_platform_common PUBLIC
        "-framework IOKit"
        "-framework CoreFoundation"
    )
endif()

if(MSVC)
    target_compile_options(deskmate_platform_common PRIVATE /W4 /utf-8)
else()
    target_compile_options(deskmate_platform_common PRIVATE
        -Wall -Wextra -Wpedantic)
endif()
