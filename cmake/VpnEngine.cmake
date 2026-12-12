# Builds the browser-only VPN engine (app/vpn_engine: Rust, userspace WireGuard + TCP/IP, SOCKS5 for Veyra only;
# protocol in docs/bridge/vpn_engine.md) with the same cargo and pinned toolchain as Shields (cmake/Rust.cmake,
# which must be included first).
#
#   VEYRA_VPN_ENGINE_BIN       the veyra-vpn executable (copied next to veyra.exe / into Veyra.app/Contents/MacOS
#                              by app/CMakeLists.txt; packaged and signed with the rest)
#   VEYRA_VPN_TESTPEER_BIN     the test-only WireGuard peer + benchmark (only with VEYRA_TEST_HOOKS; never inside
#                              the app bundle, excluded from packages)
#
# Dependencies come from crates.io, pinned by the committed Cargo.lock (--locked) and checked by cargo's checksums.
# The target dir is separate from Shields' so both crates can build in parallel.

set(VEYRA_VPN_CRATE_DIR "${CMAKE_SOURCE_DIR}/app/vpn_engine")

file(STRINGS "${VEYRA_VPN_CRATE_DIR}/rust-toolchain.toml" _vpn_channel REGEX "^channel *= *\"")
string(REGEX REPLACE "^channel *= *\"([^\"]+)\".*" "\\1" _vpn_rust "${_vpn_channel}")
if(NOT _vpn_rust STREQUAL VEYRA_RUST_VERSION)
  message(FATAL_ERROR "app/vpn_engine/rust-toolchain.toml pins Rust ${_vpn_rust}, Shields pins ${VEYRA_RUST_VERSION}: keep them equal")
endif()

set(VEYRA_VPN_TARGET_DIR "${CMAKE_BINARY_DIR}/rust-target-vpn")
set(_vpn_out "${VEYRA_VPN_TARGET_DIR}/${VEYRA_RUST_TRIPLE}/release")
set(VEYRA_VPN_ENGINE_BIN "${_vpn_out}/veyra-vpn${CMAKE_EXECUTABLE_SUFFIX}")
set(_vpn_outputs "${VEYRA_VPN_ENGINE_BIN}")
if(VEYRA_TEST_HOOKS)
  # One cargo run builds both programs. The test-peer feature only adds the test peer's module to the library;
  # the engine's code paths have no feature switches (tests/security/check_test_code.ps1 checks the release
  # engine for test-peer strings).
  set(VEYRA_VPN_TESTPEER_BIN "${_vpn_out}/veyra-vpn-testpeer${CMAKE_EXECUTABLE_SUFFIX}")
  list(APPEND _vpn_outputs "${VEYRA_VPN_TESTPEER_BIN}")
  set(_vpn_cargo_args --features test-peer --bins)
else()
  set(VEYRA_VPN_TESTPEER_BIN "")
  set(_vpn_cargo_args --bin veyra-vpn)
endif()

set(_vpn_env RUSTUP_AUTO_INSTALL=0 "CARGO_TARGET_DIR=${VEYRA_VPN_TARGET_DIR}")
if(VEYRA_RUSTC)
  list(APPEND _vpn_env "RUSTC=${VEYRA_RUSTC}")  # cmake/Rust.cmake: cargo must find rustc whatever the PATH
endif()
if(VEYRA_RUSTDOC)
  list(APPEND _vpn_env "RUSTDOC=${VEYRA_RUSTDOC}")
endif()
if(VEYRA_RUSTUP_TOOLCHAIN_USED)
  list(APPEND _vpn_env "RUSTUP_TOOLCHAIN=${VEYRA_RUSTUP_TOOLCHAIN_USED}")
endif()
if(OS_MAC AND CMAKE_OSX_DEPLOYMENT_TARGET)
  list(APPEND _vpn_env "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()

file(GLOB_RECURSE _vpn_srcs CONFIGURE_DEPENDS "${VEYRA_VPN_CRATE_DIR}/src/*.rs")
add_custom_command(
  OUTPUT ${_vpn_outputs}
  # The working directory matters: cargo reads .cargo/config.toml (static CRT, CFG) relative to it.
  COMMAND ${CMAKE_COMMAND} -E env ${_vpn_env}
          "${VEYRA_CARGO}" build --release --locked --target ${VEYRA_RUST_TRIPLE}
          --manifest-path "${VEYRA_VPN_CRATE_DIR}/Cargo.toml" ${_vpn_cargo_args}
  WORKING_DIRECTORY "${VEYRA_VPN_CRATE_DIR}"
  DEPENDS ${_vpn_srcs}
          "${VEYRA_VPN_CRATE_DIR}/Cargo.toml"
          "${VEYRA_VPN_CRATE_DIR}/Cargo.lock"
          "${VEYRA_VPN_CRATE_DIR}/rust-toolchain.toml"
          "${VEYRA_VPN_CRATE_DIR}/.cargo/config.toml"
  COMMENT "Building the VPN engine (Rust, WireGuard)"
  USES_TERMINAL
  VERBATIM)
add_custom_target(veyra_vpn_engine_build DEPENDS ${_vpn_outputs})

# ctest (test builds): the crate's own tests (unit + the real engine against the test peer), and a short benchmark
# run as a smoke test. Registered from the root CMakeLists after enable_testing().
function(veyra_vpn_engine_add_tests)
  if(NOT VEYRA_TEST_HOOKS)
    return()
  endif()
  add_test(NAME vpn_engine_cargo_tests
    COMMAND ${CMAKE_COMMAND} -E env ${_vpn_env}
            "${VEYRA_CARGO}" test --release --locked --target ${VEYRA_RUST_TRIPLE}
            --manifest-path "${VEYRA_VPN_CRATE_DIR}/Cargo.toml" --features test-peer
    WORKING_DIRECTORY "${VEYRA_VPN_CRATE_DIR}")
  set_tests_properties(vpn_engine_cargo_tests PROPERTIES TIMEOUT 900 LABELS "vpn")
  add_test(NAME vpn_engine_bench_smoke
    COMMAND "${VEYRA_VPN_TESTPEER_BIN}" bench --engine "${VEYRA_VPN_ENGINE_BIN}" --seconds 1 --streams 2)
  set_tests_properties(vpn_engine_bench_smoke PROPERTIES TIMEOUT 120 LABELS "vpn")
endfunction()
