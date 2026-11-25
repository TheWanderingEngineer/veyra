# Downloads, verifies (SHA-256) and extracts the pinned CEF binary distribution, or checks a locally built
# one against its pin. Covers: BLD-004, BLD-010 (ADR-0006, THREAT_MODEL R15)
#
# Outputs:
#   CEF_ROOT  - path to the extracted distribution (contains cmake/FindCEF.cmake)
#
# The cache directory can be moved off the system drive with either:
#   -DVEYRA_CEF_CACHE_DIR=<path>   or   environment variable VEYRA_CEF_CACHE_DIR

include("${CMAKE_CURRENT_LIST_DIR}/cef_version.cmake")

if(WIN32)
  set(VEYRA_CEF_PLATFORM "windows64")
  set(_cef_dll_rel "Release/libcef.dll")
elseif(APPLE)
  if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64" AND NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    message(FATAL_ERROR "Veyra targets macOS Apple Silicon (arm64) only. See requirements PLT-003.")
  endif()
  set(VEYRA_CEF_PLATFORM "macosarm64")
  set(_cef_dll_rel "Release/Chromium Embedded Framework.framework/Chromium Embedded Framework")
else()
  message(FATAL_ERROR "Unsupported platform. Linux is a planned post-1.0 target (PLT-010).")
endif()

if(NOT VEYRA_CEF_CACHE_DIR)
  if(DEFINED ENV{VEYRA_CEF_CACHE_DIR})
    set(VEYRA_CEF_CACHE_DIR "$ENV{VEYRA_CEF_CACHE_DIR}")
  else()
    set(VEYRA_CEF_CACHE_DIR "${CMAKE_SOURCE_DIR}/third_party/cef")
  endif()
endif()
file(TO_CMAKE_PATH "${VEYRA_CEF_CACHE_DIR}" VEYRA_CEF_CACHE_DIR)
set(VEYRA_CEF_CACHE_DIR "${VEYRA_CEF_CACHE_DIR}" CACHE PATH "Where CEF distributions are downloaded and extracted" FORCE)

# Locally built CEF (ADR-0006: proprietary codecs). -DVEYRA_CEF_ROOT=<distribution folder> uses that folder
# instead of the download. It must match the committed pin cmake/cef_local_build.cmake exactly (every
# binary and resource file, the build-time sources, the GN args; THREAT_MODEL R15, audit F1); after an
# engine rebuild, update the pin with tools/pin_local_cef.ps1.
# The environment variable VEYRA_CEF_ROOT is honoured only by builds with test hooks (the dev and debug
# presets): a build without them (win-x64-release) takes the engine from -DVEYRA_CEF_ROOT only, so a
# stray environment variable cannot switch the engine that ships. (A value in the build folder's
# CMakeCache.txt counts as given with -D: it was.)
set(_cef_root_from "")
if(VEYRA_CEF_ROOT)
  set(_cef_root_from "-DVEYRA_CEF_ROOT")
  set(_cef_local "${VEYRA_CEF_ROOT}")
elseif(DEFINED ENV{VEYRA_CEF_ROOT} AND NOT "$ENV{VEYRA_CEF_ROOT}" STREQUAL "")
  if(VEYRA_TEST_HOOKS)
    set(_cef_root_from "environment variable VEYRA_CEF_ROOT (allowed: test hooks build)")
    set(_cef_local "$ENV{VEYRA_CEF_ROOT}")
  else()
    message(WARNING "Environment variable VEYRA_CEF_ROOT=$ENV{VEYRA_CEF_ROOT} is IGNORED: a build without "
                    "test hooks (release preset) uses the local CEF only with an explicit -DVEYRA_CEF_ROOT.")
  endif()
endif()

if(_cef_root_from)
  include("${CMAKE_CURRENT_LIST_DIR}/CefLocalPin.cmake")
  include("${CMAKE_CURRENT_LIST_DIR}/cef_local_build.cmake")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/cef_local_build.cmake" "${CMAKE_CURRENT_LIST_DIR}/CefLocalPin.cmake")
  file(TO_CMAKE_PATH "${_cef_local}" _cef_local)
  if(VEYRA_CEF_ROOT)
    set(VEYRA_CEF_ROOT "${_cef_local}" CACHE PATH "Locally built CEF distribution (ADR-0006)" FORCE)
  endif()
  set(_pin_hint "If this is a deliberate engine rebuild, pin it: tools/pin_local_cef.ps1 -CefRoot <folder>, review the diff of cmake/cef_local_build.cmake, commit.")
  if(NOT EXISTS "${_cef_local}/cmake/FindCEF.cmake" OR NOT EXISTS "${_cef_local}/include/cef_version.h")
    message(FATAL_ERROR "VEYRA_CEF_ROOT is not a CEF binary distribution: ${_cef_local}")
  endif()
  file(STRINGS "${_cef_local}/include/cef_version.h" _cef_ver_line REGEX "^#define CEF_VERSION ")
  string(FIND "${_cef_ver_line}" "\"${VEYRA_CEF_VERSION}\"" _cef_ver_at)
  if(_cef_ver_at EQUAL -1)
    message(FATAL_ERROR "VEYRA_CEF_ROOT has ${_cef_ver_line}, expected ${VEYRA_CEF_VERSION}")
  endif()
  if(NOT VEYRA_CEF_LOCAL_VERSION STREQUAL VEYRA_CEF_VERSION)
    message(FATAL_ERROR "cmake/cef_local_build.cmake pins CEF ${VEYRA_CEF_LOCAL_VERSION}, cmake/cef_version.cmake "
                        "${VEYRA_CEF_VERSION}. ${_pin_hint}")
  endif()

  # GN args: the recorded text must satisfy the rules and match its own hash; an args.gn found next to
  # the distribution (its Chromium build folder) or given with -DVEYRA_CEF_ARGS_GN must be the recorded one.
  veyra_cef_check_args("${VEYRA_CEF_LOCAL_ARGS_GN}" _args_err)
  if(_args_err)
    message(FATAL_ERROR "cmake/cef_local_build.cmake: the pinned GN args break the rules: ${_args_err}")
  endif()
  veyra_cef_args_sha256("${VEYRA_CEF_LOCAL_ARGS_GN}" _args_sha)
  if(NOT _args_sha STREQUAL VEYRA_CEF_LOCAL_ARGS_SHA256)
    message(FATAL_ERROR "cmake/cef_local_build.cmake: the GN args text does not match "
                        "VEYRA_CEF_LOCAL_ARGS_SHA256 (edited by hand?). ${_pin_hint}")
  endif()
  set(VEYRA_CEF_ARGS_GN "" CACHE FILEPATH "args.gn of the local CEF build (default: found next to VEYRA_CEF_ROOT)")
  set(_args_file "${VEYRA_CEF_ARGS_GN}")
  if(NOT _args_file)
    veyra_cef_find_args_gn("${_cef_local}" _args_file)
  endif()
  if(_args_file)
    if(NOT EXISTS "${_args_file}")
      message(FATAL_ERROR "VEYRA_CEF_ARGS_GN not found: ${_args_file}")
    endif()
    file(READ "${_args_file}" _args_text)
    veyra_cef_args_sha256("${_args_text}" _args_have)
    if(NOT _args_have STREQUAL VEYRA_CEF_LOCAL_ARGS_SHA256)
      message(FATAL_ERROR "Local CEF: ${_args_file} (SHA-256 ${_args_have}) is not the pinned GN args "
                          "(${VEYRA_CEF_LOCAL_ARGS_SHA256}). ${_pin_hint}")
    endif()
    set(_args_note "match the pin (${_args_file})")
  else()
    set(_args_note "args.gn not found next to the distribution: not re-read (the pin's args were checked when it was made)")
  endif()

  # Binaries and resources: exactly the pinned files with the pinned hashes.
  veyra_cef_binary_hashes("${_cef_local}" _have_entries)
  set(_errors "")
  set(_pinned_paths "")
  set(_libcef_sha "")
  foreach(_e IN LISTS VEYRA_CEF_LOCAL_FILES)
    string(FIND "${_e}" "|" _bar REVERSE)
    string(SUBSTRING "${_e}" 0 ${_bar} _path)
    list(APPEND _pinned_paths "${_path}")
    if(_path STREQUAL _cef_dll_rel)
      math(EXPR _from "${_bar} + 1")
      string(SUBSTRING "${_e}" ${_from} -1 _libcef_sha)
    endif()
    list(FIND _have_entries "${_e}" _found)
    if(_found EQUAL -1)
      if(EXISTS "${_cef_local}/${_path}")
        list(APPEND _errors "  changed: ${_path}")
      else()
        list(APPEND _errors "  missing: ${_path}")
      endif()
    endif()
  endforeach()
  foreach(_e IN LISTS _have_entries)
    string(FIND "${_e}" "|" _bar REVERSE)
    string(SUBSTRING "${_e}" 0 ${_bar} _path)
    list(FIND _pinned_paths "${_path}" _found)
    if(_found EQUAL -1)
      list(APPEND _errors "  not in the pin: ${_path}")
    endif()
  endforeach()
  veyra_cef_source_digest("${_cef_local}" _sources_have)
  if(NOT _sources_have STREQUAL VEYRA_CEF_LOCAL_SOURCES_SHA256)
    list(APPEND _errors "  build-time sources (include/, libcef_dll/, cmake/, tests/gtest/): digest ${_sources_have}, pinned ${VEYRA_CEF_LOCAL_SOURCES_SHA256}")
  endif()
  if(_errors)
    list(JOIN _errors "\n" _err_text)
    message(FATAL_ERROR "Local CEF ${_cef_local} does NOT match the pin cmake/cef_local_build.cmake "
                        "(pinned ${VEYRA_CEF_LOCAL_PINNED_ON}):\n${_err_text}\n${_pin_hint}")
  endif()

  set(CEF_ROOT "${_cef_local}")
  list(LENGTH VEYRA_CEF_LOCAL_FILES _pinned_count)
  message(NOTICE "
=====================================================================================
 Veyra engine: LOCALLY BUILT CEF ${VEYRA_CEF_VERSION} (ADR-0006, proprietary codecs)
   folder:     ${CEF_ROOT}
   chosen by:  ${_cef_root_from}
   pin:        cmake/cef_local_build.cmake (pinned ${VEYRA_CEF_LOCAL_PINNED_ON}): ${_pinned_count} files and the sources match
   libcef:     SHA-256 ${_libcef_sha}
   GN args:    ${_args_note}
=====================================================================================")
  return()
endif()

set(_sha_var "VEYRA_CEF_SHA256_${VEYRA_CEF_PLATFORM}")
set(VEYRA_CEF_SHA256 "${${_sha_var}}")
string(LENGTH "${VEYRA_CEF_SHA256}" _sha_len)
if(NOT _sha_len EQUAL 64 OR NOT VEYRA_CEF_SHA256 MATCHES "^[0-9a-f]+$")
  message(FATAL_ERROR "No SHA-256 pinned for ${VEYRA_CEF_PLATFORM} in cmake/cef_version.cmake")
endif()

set(_cef_name "cef_binary_${VEYRA_CEF_VERSION}_${VEYRA_CEF_PLATFORM}")
set(_cef_archive "${VEYRA_CEF_CACHE_DIR}/${_cef_name}.tar.bz2")
set(CEF_ROOT "${VEYRA_CEF_CACHE_DIR}/${_cef_name}")
set(_cef_marker "${CEF_ROOT}/.veyra-verified-sha256")

set(_cef_ok FALSE)
if(EXISTS "${_cef_marker}" AND EXISTS "${CEF_ROOT}/cmake/FindCEF.cmake")
  file(READ "${_cef_marker}" _marker_hash)
  string(STRIP "${_marker_hash}" _marker_hash)
  if(_marker_hash STREQUAL VEYRA_CEF_SHA256)
    set(_cef_ok TRUE)
  endif()
endif()

if(NOT _cef_ok)
  file(MAKE_DIRECTORY "${VEYRA_CEF_CACHE_DIR}")

  if(EXISTS "${_cef_archive}")
    file(SHA256 "${_cef_archive}" _have_hash)
    if(NOT _have_hash STREQUAL VEYRA_CEF_SHA256)
      message(WARNING "Cached CEF archive hash mismatch; re-downloading.")
      file(REMOVE "${_cef_archive}")
    endif()
  endif()

  if(NOT EXISTS "${_cef_archive}")
    string(REPLACE "+" "%2B" _cef_url_name "${_cef_name}")
    set(_cef_url "${VEYRA_CEF_DOWNLOAD_BASE}/${_cef_url_name}.tar.bz2")
    message(STATUS "Downloading CEF ${VEYRA_CEF_VERSION} (${VEYRA_CEF_PLATFORM})")
    file(DOWNLOAD "${_cef_url}" "${_cef_archive}.part"
      SHOW_PROGRESS
      TLS_VERIFY ON
      EXPECTED_HASH SHA256=${VEYRA_CEF_SHA256}
      STATUS _dl_status)
    list(GET _dl_status 0 _dl_code)
    if(NOT _dl_code EQUAL 0)
      file(REMOVE "${_cef_archive}.part")
      message(FATAL_ERROR "CEF download failed: ${_dl_status}")
    endif()
    file(RENAME "${_cef_archive}.part" "${_cef_archive}")
  endif()

  message(STATUS "Extracting ${_cef_name}")
  if(EXISTS "${CEF_ROOT}")
    file(REMOVE_RECURSE "${CEF_ROOT}")
  endif()
  file(ARCHIVE_EXTRACT INPUT "${_cef_archive}" DESTINATION "${VEYRA_CEF_CACHE_DIR}")
  if(NOT EXISTS "${CEF_ROOT}/cmake/FindCEF.cmake")
    message(FATAL_ERROR "CEF archive did not contain the expected layout: ${CEF_ROOT}")
  endif()
  file(WRITE "${_cef_marker}" "${VEYRA_CEF_SHA256}\n")
endif()

# The archive is pinned; the extracted folder is trusted from the marker on (it lives in the build
# machine's cache). The engine hash below is for the build log.
set(_libcef_sha "(not found)")
if(EXISTS "${CEF_ROOT}/${_cef_dll_rel}")
  file(SHA256 "${CEF_ROOT}/${_cef_dll_rel}" _libcef_sha)
endif()
message(NOTICE "
=====================================================================================
 Veyra engine: PREBUILT CEF ${VEYRA_CEF_VERSION} (no proprietary codecs)
   folder:     ${CEF_ROOT}
   archive:    ${_cef_name}.tar.bz2, SHA-256 pinned in cmake/cef_version.cmake
   libcef:     SHA-256 ${_libcef_sha}
=====================================================================================")
