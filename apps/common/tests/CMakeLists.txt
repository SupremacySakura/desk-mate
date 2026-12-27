add_executable(deskmate-platform-tests platform_tests.cpp)

target_link_libraries(deskmate-platform-tests PRIVATE
    deskmate_platform_common
)

add_test(NAME deskmate-platform-tests COMMAND deskmate-platform-tests)

add_executable(deskmate-wire-compat-tests wire_compat_tests.cpp)
target_link_libraries(deskmate-wire-compat-tests PRIVATE
    deskmate_platform_common
)
add_test(NAME deskmate-wire-compat-tests COMMAND deskmate-wire-compat-tests)

add_executable(deskmate-aoa-hid-tests aoa_hid_tests.cpp)
target_link_libraries(deskmate-aoa-hid-tests PRIVATE
    deskmate_platform_common
)
add_test(NAME deskmate-aoa-hid-tests COMMAND deskmate-aoa-hid-tests)

add_executable(deskmate-input-share-tests input_share_tests.cpp)
target_link_libraries(deskmate-input-share-tests PRIVATE
    deskmate_platform_common
)
add_test(NAME deskmate-input-share-tests COMMAND deskmate-input-share-tests)

add_executable(deskmate-aoa-session-tests aoa_session_tests.cpp)
target_link_libraries(deskmate-aoa-session-tests PRIVATE
    deskmate_platform_common
)
target_include_directories(deskmate-aoa-session-tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../windows-host/include
)
target_sources(deskmate-aoa-session-tests PRIVATE
    ../../windows-host/src/aoa_links.cpp
)
add_test(NAME deskmate-aoa-session-tests COMMAND deskmate-aoa-session-tests)

add_executable(deskmate-update-tests update_tests.cpp)
target_link_libraries(deskmate-update-tests PRIVATE
    deskmate_platform_common
)
add_test(NAME deskmate-update-tests COMMAND deskmate-update-tests)

add_executable(deskmate-lan-core-tests ../../../core/tests/lan_core_tests.cpp)
target_link_libraries(deskmate-lan-core-tests PRIVATE
    deskmate_protocol
)
add_test(NAME deskmate-lan-core-tests COMMAND deskmate-lan-core-tests)

add_executable(deskmate-lan-host-service-tests lan_host_service_tests.cpp)
target_link_libraries(deskmate-lan-host-service-tests PRIVATE
    deskmate_platform_common
)
add_test(NAME deskmate-lan-host-service-tests COMMAND deskmate-lan-host-service-tests)

add_executable(deskmate-lan-client-server-e2e-tests lan_client_server_e2e_tests.cpp)
target_link_libraries(deskmate-lan-client-server-e2e-tests PRIVATE
    deskmate_platform_common
)
add_test(NAME deskmate-lan-client-server-e2e-tests COMMAND deskmate-lan-client-server-e2e-tests)
