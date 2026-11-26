# Auto-update dependencies and build configuration (ADR-0004, docs/RELEASE.md).
# Covers: UPD-002 (Ed25519), UPD-008 (single version source), BLD-005 (pinned,
# hash-verified downloads), requirements 0.6 #4.
#
#  - Monocypher 4.0.2 (Ed25519 with SHA-512, RFC 8032; BSD-2-Clause OR CC0-1.0)
#  - miniz 3.0.2 (zip/deflate for update packages; MIT)
# Both are downloaded once into the dependency cache next to the CEF
# distributions and verified by SHA-256 (as for SQLite). Static target:
# `veyra_update_deps`.
#
# Generated header ${VEYRA_GENERATED_DIR}/veyra_build_config.h:
#   VEYRA_VERSION              "MAJOR.MINOR.PATCH" (project(VERSION) in the
#                              top-level CMakeLists.txt: the single source)
#   VEYRA_UPDATE_PUBLIC_KEYS   embedded Ed25519 public keys (hex, from
#                              resources/update/update_public_key.txt; empty
#                              while the file holds the placeholder -> every
#                              update is rejected, fail closed)
#   VEYRA_UPDATE_TEST_HOOKS    1 only when VEYRA_UPDATE_TEST_HOOKS=ON (dev and
#                              debug presets): test key file, version override,
#                              fast schedule. OFF in release presets.
#   VEYRA_SYNC_DEFAULT_SERVER  build-time default sync server URL ("" = none)
#   VEYRA_UPDATE_DEFAULT_FEED  build-time default feed URL ("" = updates off
#                              until the user sets one)

set(_deps_cache "${VEYRA_CEF_CACHE_DIR}/deps")
file(MAKE_DIRECTORY "${_deps_cache}")

# Downloads |url| to |archive| unless a copy with the right SHA-256 exists.
function(_veyra_fetch_archive url archive sha256)
  if(EXISTS "${archive}")
    file(SHA256 "${archive}" _have)
    if(_have STREQUAL sha256)
      return()
    endif()
    message(FATAL_ERROR "Cached archive hash mismatch: ${archive}")
  endif()
  message(STATUS "Downloading ${url}")
  file(DOWNLOAD "${url}" "${archive}.part" TLS_VERIFY ON
    EXPECTED_HASH SHA256=${sha256} STATUS _dl)
  list(GET _dl 0 _dl_code)
  if(NOT _dl_code EQUAL 0)
    file(REMOVE "${archive}.part")
    message(FATAL_ERROR "Download failed: ${url}: ${_dl}")
  endif()
  file(RENAME "${archive}.part" "${archive}")
endfunction()

# --- Monocypher ---------------------------------------------------------------
# https://monocypher.org/download/ ; the SHA-512 published there
# (monocypher-4.0.2.tar.gz.sha512) was checked before pinning the SHA-256.
set(VEYRA_MONOCYPHER_VERSION "4.0.2")
set(VEYRA_MONOCYPHER_SHA256 "38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c")
set(_mono_name "monocypher-${VEYRA_MONOCYPHER_VERSION}")
set(_mono_dir "${_deps_cache}/${_mono_name}")
if(NOT EXISTS "${_mono_dir}/src/optional/monocypher-ed25519.c")
  _veyra_fetch_archive("https://monocypher.org/download/${_mono_name}.tar.gz"
    "${_deps_cache}/${_mono_name}.tar.gz" "${VEYRA_MONOCYPHER_SHA256}")
  file(ARCHIVE_EXTRACT INPUT "${_deps_cache}/${_mono_name}.tar.gz"
    DESTINATION "${_deps_cache}" PATTERNS "${_mono_name}/src/*" "${_mono_name}/LICENCE.md")
endif()

# --- miniz ----------------------------------------------------------------------
# Official release asset (no published checksum; SHA-256 computed at pinning).
set(VEYRA_MINIZ_VERSION "3.0.2")
set(VEYRA_MINIZ_SHA256 "ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5")
set(_miniz_dir "${_deps_cache}/miniz-${VEYRA_MINIZ_VERSION}")
if(NOT EXISTS "${_miniz_dir}/miniz.c")
  _veyra_fetch_archive(
    "https://github.com/richgel999/miniz/releases/download/${VEYRA_MINIZ_VERSION}/miniz-${VEYRA_MINIZ_VERSION}.zip"
    "${_deps_cache}/miniz-${VEYRA_MINIZ_VERSION}.zip" "${VEYRA_MINIZ_SHA256}")
  file(MAKE_DIRECTORY "${_miniz_dir}")
  file(ARCHIVE_EXTRACT INPUT "${_deps_cache}/miniz-${VEYRA_MINIZ_VERSION}.zip"
    DESTINATION "${_miniz_dir}" PATTERNS miniz.c miniz.h LICENSE)
endif()

add_library(veyra_update_deps STATIC
  "${_mono_dir}/src/monocypher.c"
  "${_mono_dir}/src/optional/monocypher-ed25519.c"
  "${_miniz_dir}/miniz.c")
target_include_directories(veyra_update_deps PUBLIC
  "${_mono_dir}/src" "${_mono_dir}/src/optional" "${_miniz_dir}")
target_compile_definitions(veyra_update_deps PUBLIC
  # Plain mz_* names only: no zlib-compatible aliases (deflate, inflate, ...).
  MINIZ_NO_ZLIB_COMPATIBLE_NAMES=1
  PRIVATE _CRT_SECURE_NO_WARNINGS=1)
set_property(TARGET veyra_update_deps PROPERTY
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
  target_compile_options(veyra_update_deps PRIVATE /W0)  # Third-party code.
endif()
veyra_harden_third_party(veyra_update_deps)

# --- Build configuration header -------------------------------------------------
option(VEYRA_UPDATE_TEST_HOOKS
  "Test-only update hooks (test key file, version override). Never ON for releases." OFF)
# Default Veyra Sync server URL (app/features/sync; editable in Settings -> Sync). Empty = none.
set(VEYRA_SYNC_DEFAULT_SERVER "" CACHE STRING
  "Default Veyra Sync server URL baked into the build (empty = the user enters one)")
set(VEYRA_UPDATE_DEFAULT_FEED "" CACHE STRING
  "Default update feed URL baked into the build (empty = updates off until configured)")

set(VEYRA_UPDATE_KEY_FILE "${CMAKE_SOURCE_DIR}/resources/update/update_public_key.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${VEYRA_UPDATE_KEY_FILE}")
file(STRINGS "${VEYRA_UPDATE_KEY_FILE}" _key_lines)
set(_keys "")
set(_placeholder OFF)
foreach(_line IN LISTS _key_lines)
  string(STRIP "${_line}" _line)
  if(_line STREQUAL "" OR _line MATCHES "^#")
    continue()
  endif()
  if(_line STREQUAL "PLACEHOLDER")
    set(_placeholder ON)
  elseif(_line MATCHES "^ed25519:([0-9a-fA-F]+)$")
    # Copy the capture first: any later MATCHES would reset CMAKE_MATCH_1.
    set(_hex "${CMAKE_MATCH_1}")
    string(LENGTH "${_hex}" _len)
    if(NOT _len EQUAL 64)
      message(FATAL_ERROR "${VEYRA_UPDATE_KEY_FILE}: an ed25519 key is 64 hex digits")
    endif()
    string(TOLOWER "${_hex}" _hex)
    string(APPEND _keys "\"${_hex}\", ")
  else()
    message(FATAL_ERROR "${VEYRA_UPDATE_KEY_FILE}: unexpected line '${_line}'")
  endif()
endforeach()
if(_placeholder AND NOT _keys STREQUAL "")
  message(FATAL_ERROR "${VEYRA_UPDATE_KEY_FILE}: remove PLACEHOLDER when adding a key")
endif()
if(_keys STREQUAL "")
  message(STATUS "Update signing key: placeholder (updates fail closed in this build)")
endif()

# General test hooks of the browser (TST-003: loopback remote-debugging port on
# an explicit test switch, app/core/test_hooks.cc). Same rule: never ON for a
# release; tests/security/scan_forbidden_switches.ps1 checks the presets.
option(VEYRA_TEST_HOOKS
  "Test-only browser hooks (loopback remote debugging for CDP tests). Never ON for releases." OFF)
if(VEYRA_TEST_HOOKS)
  set(VEYRA_TEST_HOOKS_VALUE 1)
  message(STATUS "Browser test hooks: ON (development build; never ship this)")
else()
  set(VEYRA_TEST_HOOKS_VALUE 0)
endif()

if(VEYRA_UPDATE_TEST_HOOKS)
  set(VEYRA_UPDATE_TEST_HOOKS_VALUE 1)
  message(STATUS "Update test hooks: ON (development build; never ship this)")
else()
  set(VEYRA_UPDATE_TEST_HOOKS_VALUE 0)
endif()

set(VEYRA_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
file(CONFIGURE OUTPUT "${VEYRA_GENERATED_DIR}/veyra_build_config.h" CONTENT
"// Generated by cmake/UpdateDeps.cmake. Do not edit.
#pragma once
#define VEYRA_VERSION \"${PROJECT_VERSION}\"
#define VEYRA_VERSION_MAJOR ${PROJECT_VERSION_MAJOR}
#define VEYRA_VERSION_MINOR ${PROJECT_VERSION_MINOR}
#define VEYRA_VERSION_PATCH ${PROJECT_VERSION_PATCH}
#define VEYRA_UPDATE_TEST_HOOKS ${VEYRA_UPDATE_TEST_HOOKS_VALUE}
#define VEYRA_TEST_HOOKS ${VEYRA_TEST_HOOKS_VALUE}
#define VEYRA_UPDATE_DEFAULT_FEED \"${VEYRA_UPDATE_DEFAULT_FEED}\"
#define VEYRA_SYNC_DEFAULT_SERVER \"${VEYRA_SYNC_DEFAULT_SERVER}\"
// Hex Ed25519 public keys trusted for updates (empty: placeholder key file).
#define VEYRA_UPDATE_PUBLIC_KEYS { ${_keys}nullptr }
")

# --- CEF-free update core for the launcher and veyra_release_tool -------------
# (veyra.dll and the unit tests compile the same sources through their
# app/services globs.)
file(GLOB VEYRA_UPDATE_CORE_SRCS CONFIGURE_DEPENDS
  "${CMAKE_SOURCE_DIR}/app/services/update/*.cc"
  "${CMAKE_SOURCE_DIR}/app/services/update/*.h")
add_library(veyra_update_core STATIC ${VEYRA_UPDATE_CORE_SRCS})
SET_LIBRARY_TARGET_PROPERTIES(veyra_update_core)
veyra_target_options(veyra_update_core NO_LINK)
target_include_directories(veyra_update_core PUBLIC "${CMAKE_SOURCE_DIR}")
target_link_libraries(veyra_update_core PUBLIC veyra_update_deps)
