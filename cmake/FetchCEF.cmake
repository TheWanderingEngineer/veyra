# Downloads, verifies (SHA-256) and extracts the pinned CEF binary distribution.
# Covers: BLD-004
#
# Outputs:
#   CEF_ROOT  - path to the extracted distribution (contains cmake/FindCEF.cmake)
#
# The cache directory can be moved off the system drive with either:
#   -DVEYRA_CEF_CACHE_DIR=<path>   or   environment variable VEYRA_CEF_CACHE_DIR

include("${CMAKE_CURRENT_LIST_DIR}/cef_version.cmake")

if(WIN32)
  set(VEYRA_CEF_PLATFORM "windows64")
elseif(APPLE)
  if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64" AND NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    message(FATAL_ERROR "Veyra targets macOS Apple Silicon (arm64) only. See requirements PLT-003.")
  endif()
  set(VEYRA_CEF_PLATFORM "macosarm64")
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

# Locally built CEF (ADR-0006: proprietary codecs). -DVEYRA_CEF_ROOT=<distribution folder> or environment
# variable VEYRA_CEF_ROOT uses that folder instead of the download. It must be the same CEF version as
# the pin above (same headers and API), checked against include/cef_version.h.
if(NOT VEYRA_CEF_ROOT AND DEFINED ENV{VEYRA_CEF_ROOT})
  set(VEYRA_CEF_ROOT "$ENV{VEYRA_CEF_ROOT}")
endif()
if(VEYRA_CEF_ROOT)
  file(TO_CMAKE_PATH "${VEYRA_CEF_ROOT}" VEYRA_CEF_ROOT)
  set(VEYRA_CEF_ROOT "${VEYRA_CEF_ROOT}" CACHE PATH "Locally built CEF distribution (ADR-0006)" FORCE)
  if(NOT EXISTS "${VEYRA_CEF_ROOT}/cmake/FindCEF.cmake" OR NOT EXISTS "${VEYRA_CEF_ROOT}/include/cef_version.h")
    message(FATAL_ERROR "VEYRA_CEF_ROOT is not a CEF binary distribution: ${VEYRA_CEF_ROOT}")
  endif()
  file(STRINGS "${VEYRA_CEF_ROOT}/include/cef_version.h" _cef_ver_line REGEX "^#define CEF_VERSION ")
  string(FIND "${_cef_ver_line}" "\"${VEYRA_CEF_VERSION}\"" _cef_ver_at)
  if(_cef_ver_at EQUAL -1)
    message(FATAL_ERROR "VEYRA_CEF_ROOT has ${_cef_ver_line}, expected ${VEYRA_CEF_VERSION}")
  endif()
  set(CEF_ROOT "${VEYRA_CEF_ROOT}")
  message(STATUS "CEF_ROOT (local build): ${CEF_ROOT}")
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

message(STATUS "CEF_ROOT: ${CEF_ROOT}")
