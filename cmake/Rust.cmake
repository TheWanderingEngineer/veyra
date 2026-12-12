# Builds the Shields engine crate (app/services/shields/rust: Brave's
# adblock-rust behind a C ABI, ADR-0005) with cargo and exposes it as the
# imported static library target `veyra_shields_rust`.
#
# Toolchain: pinned in app/services/shields/rust/rust-toolchain.toml. cargo is
# taken from the CARGO environment variable, then PATH, then ~/.cargo/bin.
# Configure fails with a clear message if cargo is missing or the rustc it
# runs does not report the pinned version. With rustup, a toolchain installed
# under another name (e.g. "stable") is used when its version equals the pin,
# so no download happens; rustup never auto-installs from this build.
#
# Dependencies: crates.io, pinned by the committed Cargo.lock (`--locked`),
# verified by cargo's checksums (NETWORK_ENDPOINTS.md B5). The target dir is
# inside the CMake build dir.

set(VEYRA_SHIELDS_CRATE_DIR "${CMAKE_SOURCE_DIR}/app/services/shields/rust")

# --- cargo -------------------------------------------------------------------
if(DEFINED ENV{CARGO} AND EXISTS "$ENV{CARGO}")
  set(VEYRA_CARGO "$ENV{CARGO}" CACHE FILEPATH "cargo executable" FORCE)
else()
  find_program(VEYRA_CARGO NAMES cargo
    HINTS "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin" "$ENV{CARGO_HOME}/bin")
endif()
if(NOT VEYRA_CARGO)
  message(FATAL_ERROR
    "cargo (Rust) not found. Shields needs the pinned Rust toolchain "
    "(app/services/shields/rust/rust-toolchain.toml): install rustup from "
    "https://rustup.rs, then `rustup toolchain install <version from that file>`, "
    "or point the CARGO environment variable at cargo.")
endif()
get_filename_component(_cargo_dir "${VEYRA_CARGO}" DIRECTORY)
# The rustc next to cargo (the rustup proxy), passed to every cargo run as RUSTC: rustup only puts ~/.cargo/bin on
# the child's PATH, so with Homebrew's rustup (Mac) cargo could not find rustc when the build's PATH lacks it.
find_program(VEYRA_RUSTC NAMES rustc HINTS "${_cargo_dir}" NO_DEFAULT_PATH)
if(NOT VEYRA_RUSTC)
  find_program(VEYRA_RUSTC NAMES rustc)
endif()
find_program(VEYRA_RUSTDOC NAMES rustdoc HINTS "${_cargo_dir}" NO_DEFAULT_PATH)  # cargo test (doc tests)
if(NOT VEYRA_RUSTDOC)
  find_program(VEYRA_RUSTDOC NAMES rustdoc)
endif()

file(STRINGS "${VEYRA_SHIELDS_CRATE_DIR}/rust-toolchain.toml" _channel_line REGEX "^channel *= *\"")
string(REGEX REPLACE "^channel *= *\"([^\"]+)\".*" "\\1" VEYRA_RUST_VERSION "${_channel_line}")
if(NOT VEYRA_RUST_VERSION)
  message(FATAL_ERROR "Cannot read the pinned Rust version from rust-toolchain.toml")
endif()

# Runs rustc (via the rustup proxy next to cargo, if any) for |toolchain| and
# stores its version in |out| ("" if it fails).
function(_veyra_rustc_version toolchain out)
  set(_env RUSTUP_AUTO_INSTALL=0)
  if(toolchain)
    list(APPEND _env "RUSTUP_TOOLCHAIN=${toolchain}")
  endif()
  find_program(_rustc NAMES rustc HINTS "${_cargo_dir}" NO_DEFAULT_PATH)
  if(NOT _rustc)
    find_program(_rustc NAMES rustc)
  endif()
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E env ${_env} "${_rustc}" --version
    WORKING_DIRECTORY "${VEYRA_SHIELDS_CRATE_DIR}"
    OUTPUT_VARIABLE _v ERROR_QUIET RESULT_VARIABLE _rc
    OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(_rc EQUAL 0 AND _v MATCHES "^rustc ([0-9]+\\.[0-9]+\\.[0-9]+)")
    set(${out} "${CMAKE_MATCH_1}" PARENT_SCOPE)
  else()
    set(${out} "" PARENT_SCOPE)
  endif()
endfunction()

set(VEYRA_RUSTUP_TOOLCHAIN "" CACHE STRING
  "rustup toolchain used for the Shields crate (empty: auto-detect; must report the pinned version)")
set(_toolchain "${VEYRA_RUSTUP_TOOLCHAIN}")
if(_toolchain)
  _veyra_rustc_version("${_toolchain}" _have)
else()
  # 1) The pinned toolchain itself (rust-toolchain.toml), 2) "stable" if it is
  #    the same version (common on developer machines).
  _veyra_rustc_version("" _have)
  if(NOT _have STREQUAL VEYRA_RUST_VERSION)
    _veyra_rustc_version("stable" _stable)
    if(_stable STREQUAL VEYRA_RUST_VERSION)
      set(_toolchain "stable")
      set(_have "${_stable}")
    endif()
  endif()
endif()
if(NOT _have STREQUAL VEYRA_RUST_VERSION)
  message(FATAL_ERROR
    "Rust ${VEYRA_RUST_VERSION} is required (app/services/shields/rust/rust-toolchain.toml), "
    "found '${_have}' with ${VEYRA_CARGO}. Run `rustup toolchain install ${VEYRA_RUST_VERSION}` "
    "or set -DVEYRA_RUSTUP_TOOLCHAIN=<installed toolchain of that version>.")
endif()
message(STATUS "Rust ${_have} (${VEYRA_CARGO}${_toolchain}) for the Shields engine")

# --- target triple / library -------------------------------------------------
set(VEYRA_RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/rust-target")
if(OS_WINDOWS)
  set(_triple "x86_64-pc-windows-msvc")
  set(_libname "veyra_shields.lib")
  # What Rust's std needs (`cargo rustc -- --print native-static-libs`).
  # delayimp: CEF's link flags delay-load bcryptprimitives.dll and the synch
  # API set, which Rust's std imports.
  set(_native_libs ntdll userenv ws2_32 dbghelp synchronization bcrypt advapi32 kernel32 delayimp)
elseif(OS_MAC)
  if(PROJECT_ARCH STREQUAL "x86_64")
    set(_triple "x86_64-apple-darwin")
  else()
    set(_triple "aarch64-apple-darwin")
  endif()
  set(_libname "libveyra_shields.a")
  set(_native_libs "-framework CoreFoundation" "-framework Security" System c m)
else()
  set(_triple "x86_64-unknown-linux-gnu")
  set(_libname "libveyra_shields.a")
  set(_native_libs pthread dl m)
endif()
set(VEYRA_SHIELDS_RUST_LIB "${VEYRA_RUST_TARGET_DIR}/${_triple}/release/${_libname}")
# For other crates built with the same toolchain (cmake/VpnEngine.cmake).
set(VEYRA_RUST_TRIPLE "${_triple}")
set(VEYRA_RUSTUP_TOOLCHAIN_USED "${_toolchain}")

set(_cargo_env RUSTUP_AUTO_INSTALL=0 "CARGO_TARGET_DIR=${VEYRA_RUST_TARGET_DIR}")
if(VEYRA_RUSTC)
  list(APPEND _cargo_env "RUSTC=${VEYRA_RUSTC}")
endif()
if(_toolchain)
  list(APPEND _cargo_env "RUSTUP_TOOLCHAIN=${_toolchain}")
endif()
if(OS_MAC AND CMAKE_OSX_DEPLOYMENT_TARGET)
  list(APPEND _cargo_env "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()

file(GLOB_RECURSE _rust_srcs CONFIGURE_DEPENDS "${VEYRA_SHIELDS_CRATE_DIR}/src/*.rs"
     "${VEYRA_SHIELDS_CRATE_DIR}/js/*.js")  # include_str! (scriptlets, agent, picker)
add_custom_command(
  OUTPUT "${VEYRA_SHIELDS_RUST_LIB}"
  # The working directory matters: cargo reads .cargo/config.toml (static CRT)
  # relative to it.
  COMMAND ${CMAKE_COMMAND} -E env ${_cargo_env}
          "${VEYRA_CARGO}" build --release --locked --target ${_triple}
          --manifest-path "${VEYRA_SHIELDS_CRATE_DIR}/Cargo.toml"
  WORKING_DIRECTORY "${VEYRA_SHIELDS_CRATE_DIR}"
  DEPENDS ${_rust_srcs}
          "${VEYRA_SHIELDS_CRATE_DIR}/Cargo.toml"
          "${VEYRA_SHIELDS_CRATE_DIR}/Cargo.lock"
          "${VEYRA_SHIELDS_CRATE_DIR}/rust-toolchain.toml"
          "${VEYRA_SHIELDS_CRATE_DIR}/.cargo/config.toml"
  COMMENT "Building the Shields engine (Rust, adblock-rust)"
  USES_TERMINAL
  VERBATIM)
add_custom_target(veyra_shields_rust_build DEPENDS "${VEYRA_SHIELDS_RUST_LIB}")

add_library(veyra_shields_rust STATIC IMPORTED GLOBAL)
set_target_properties(veyra_shields_rust PROPERTIES
  IMPORTED_LOCATION "${VEYRA_SHIELDS_RUST_LIB}"
  INTERFACE_LINK_LIBRARIES "${_native_libs}")
add_dependencies(veyra_shields_rust veyra_shields_rust_build)
