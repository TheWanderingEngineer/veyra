cmake_minimum_required(VERSION 3.21)

project(veyra VERSION 0.3.10 LANGUAGES C CXX)

set_property(GLOBAL PROPERTY OS_FOLDERS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
endif()

option(VEYRA_BUILD_TESTS "Build Veyra unit tests" ON)
# SES-010: crash_reporter.cfg next to the browser turns on local Crashpad
# reports (never uploaded). Off in the development/test presets: Crashpad
# starts before Veyra code runs and would write to the real
# %LOCALAPPDATA%\Veyra\User Data\Crashpad even for --veyra-user-data-dir test
# runs (docs/DIAGNOSTICS.md).
option(VEYRA_CRASH_REPORTS "Local crash reports (crash_reporter.cfg)" ON)

# Static MSVC runtime everywhere, matching CEF (/MT, /MTd). Without this CMake
# adds /MD next to CEF's /MT and every compile prints warning D9025.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Warnings as errors + release hardening for Veyra's own targets (BLD-006,
# BLD-007): veyra_target_options() / veyra_harden_third_party().
include(cmake/VeyraHardening.cmake)

# compile_commands.json for clang-tidy (tools/format_check.ps1 -Tidy, BLD-006).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# --- CEF -------------------------------------------------------------------
# Downloads + SHA-256 verifies the pinned distribution (BLD-004), sets CEF_ROOT.
include(cmake/FetchCEF.cmake)

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CEF_ROOT}/cmake")
# The Windows sandbox (bootstrap.exe loading veyra.dll) MUST stay enabled (SEC-001).
set(USE_SANDBOX ON CACHE BOOL "Chromium sandbox (must stay ON, SEC-001)" FORCE)
find_package(CEF REQUIRED)
add_subdirectory(${CEF_LIBCEF_DLL_WRAPPER_PATH} libcef_dll_wrapper)
veyra_harden_third_party(libcef_dll_wrapper)

PRINT_CEF_CONFIG()

# --- SQLite ----------------------------------------------------------------
# Pinned amalgamation, SHA3-256 verified (BLD-005); static target veyra_sqlite.
include(cmake/FetchSQLite.cmake)

# --- libsodium ---------------------------------------------------------------
# Pinned release, SHA-256 verified, built from source (BLD-005, SYNC-030); static
# target veyra_sodium (app/services/crypto/crypto.h).
include(cmake/FetchSodium.cmake)
# zstd decompressor (sync records compressed by other clients, SYNC-013); target veyra_zstd.
include(cmake/FetchZstd.cmake)

# --- Auto-update: Monocypher (Ed25519) + miniz, build config header ----------
# Pinned + SHA-256 verified; static target veyra_update_deps; the version
# above is the single source of truth (UPD-008, ADR-0004).
include(cmake/UpdateDeps.cmake)
# Public Suffix List for the password manager's same-site rule: pinned copy in resources/, SHA-256
# verified, compiled in as generated/veyra_psl_rules.inc (PWD-002).
include(cmake/PublicSuffixList.cmake)

# --- Rust: Shields engine (adblock-rust, ADR-0005) ---------------------------
# Pinned toolchain + Cargo.lock; static target veyra_shields_rust.
include(cmake/Rust.cmake)
# Browser-only VPN engine (Rust, WireGuard; docs/bridge/vpn_engine.md): veyra_vpn_engine_build.
include(cmake/VpnEngine.cmake)

# --- Veyra -----------------------------------------------------------------
add_subdirectory(app)
# Launcher/installer (Windows) and release tooling (UPD-001, UPD-004, UPD-009).
add_subdirectory(app/launcher)
add_subdirectory(tools/release)

if(VEYRA_BUILD_TESTS)
  enable_testing()
  add_subdirectory("${CEF_ROOT}/tests/gtest" cef_gtest)
  add_subdirectory(tests/unit)
  veyra_vpn_engine_add_tests()
endif()
