# Standalone C/C++ executables link one archive containing both Rust APIs.
# GPUI binaries link the crates directly through Cargo.
function(deskmate_add_standalone_cabi repo_root)
    if(TARGET deskmate_standalone_cabi)
        return()
    endif()

    find_program(DESKMATE_CARGO NAMES cargo cargo.exe
        HINTS "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin")
    if(NOT DESKMATE_CARGO)
        message(FATAL_ERROR "cargo not found; install Rust via rustup or set DESKMATE_CARGO")
    endif()

    set(cabi_target_dir "${CMAKE_CURRENT_BINARY_DIR}/cabi-target")
    set(cabi_msvc_build OFF)
    if(MSVC OR (WIN32 AND (CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC"
                          OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")))
        set(cabi_msvc_build ON)
    endif()

    if(cabi_msvc_build)
        string(TOLOWER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" cabi_msvc_arch)
        if(NOT cabi_msvc_arch)
            string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" cabi_msvc_arch)
        endif()
        if(cabi_msvc_arch MATCHES "^(x64|amd64|x86_64)$")
            set(cabi_rust_target "x86_64-pc-windows-msvc")
        elseif(cabi_msvc_arch MATCHES "^(x86|i[3-6]86)$")
            set(cabi_rust_target "i686-pc-windows-msvc")
        elseif(cabi_msvc_arch MATCHES "^(arm64|aarch64)$")
            set(cabi_rust_target "aarch64-pc-windows-msvc")
        else()
            message(FATAL_ERROR "Unsupported MSVC architecture for deskmate-cabi: '${cabi_msvc_arch}'")
        endif()

        set(cabi_archive "${cabi_target_dir}/${cabi_rust_target}/release/deskmate_cabi.lib")
        set(cabi_build_command
            "${CMAKE_COMMAND}" -E env "RUSTUP_TOOLCHAIN=stable-x86_64-pc-windows-msvc"
            "${DESKMATE_CARGO}" build --locked --release
            --manifest-path "${repo_root}/rust/Cargo.toml" --package deskmate-cabi
            --features standalone-desktop --target "${cabi_rust_target}"
            --target-dir "${cabi_target_dir}"
        )
    else()
        set(cabi_archive "${cabi_target_dir}/release/libdeskmate_cabi.a")
        set(cabi_build_command
            "${DESKMATE_CARGO}" build --locked --release
            --manifest-path "${repo_root}/rust/Cargo.toml" --package deskmate-cabi
            --features standalone-desktop --target-dir "${cabi_target_dir}"
        )
    endif()

    add_custom_target(deskmate_standalone_cabi_build
        COMMAND ${cabi_build_command}
        BYPRODUCTS "${cabi_archive}"
        COMMENT "Building DeskMate Rust C ABI archive"
        VERBATIM
    )
    add_library(deskmate_standalone_cabi STATIC IMPORTED GLOBAL)
    set_target_properties(deskmate_standalone_cabi PROPERTIES IMPORTED_LOCATION "${cabi_archive}")
    add_dependencies(deskmate_standalone_cabi deskmate_standalone_cabi_build)

    if(WIN32)
        target_link_libraries(deskmate_standalone_cabi INTERFACE
            ws2_32 iphlpapi bcrypt ntdll userenv advapi32 synchronization)
    else()
        find_package(Threads REQUIRED)
        target_link_libraries(deskmate_standalone_cabi INTERFACE Threads::Threads ${CMAKE_DL_LIBS} m)
    endif()
endfunction()
