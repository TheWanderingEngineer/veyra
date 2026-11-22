# Downloads, verifies (SHA3-256, as published on sqlite.org) and builds the
# pinned SQLite amalgamation as a static library: target `veyra_sqlite`.
# Covers: BLD-005 (pinned, hash-verified dependencies), ARC-020

set(VEYRA_SQLITE_VERSION "3540100")      # 3.54.1
set(VEYRA_SQLITE_YEAR "2026")
set(VEYRA_SQLITE_SHA3_256 "92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30")

set(_sqlite_name "sqlite-amalgamation-${VEYRA_SQLITE_VERSION}")
# Reuse the dependency cache next to the CEF distributions.
set(_sqlite_cache "${VEYRA_CEF_CACHE_DIR}/deps")
set(_sqlite_zip "${_sqlite_cache}/${_sqlite_name}.zip")
set(_sqlite_dir "${_sqlite_cache}/${_sqlite_name}")

if(NOT EXISTS "${_sqlite_dir}/sqlite3.c")
  file(MAKE_DIRECTORY "${_sqlite_cache}")
  if(NOT EXISTS "${_sqlite_zip}")
    message(STATUS "Downloading SQLite ${VEYRA_SQLITE_VERSION}")
    file(DOWNLOAD
      "https://www.sqlite.org/${VEYRA_SQLITE_YEAR}/${_sqlite_name}.zip"
      "${_sqlite_zip}.part"
      TLS_VERIFY ON
      EXPECTED_HASH SHA3_256=${VEYRA_SQLITE_SHA3_256}
      STATUS _dl)
    list(GET _dl 0 _dl_code)
    if(NOT _dl_code EQUAL 0)
      file(REMOVE "${_sqlite_zip}.part")
      message(FATAL_ERROR "SQLite download failed: ${_dl}")
    endif()
    file(RENAME "${_sqlite_zip}.part" "${_sqlite_zip}")
  else()
    file(SHA3_256 "${_sqlite_zip}" _have)
    if(NOT _have STREQUAL VEYRA_SQLITE_SHA3_256)
      message(FATAL_ERROR "Cached SQLite archive hash mismatch: ${_sqlite_zip}")
    endif()
  endif()
  file(ARCHIVE_EXTRACT INPUT "${_sqlite_zip}" DESTINATION "${_sqlite_cache}")
endif()

add_library(veyra_sqlite STATIC "${_sqlite_dir}/sqlite3.c")
target_include_directories(veyra_sqlite PUBLIC "${_sqlite_dir}")
target_compile_definitions(veyra_sqlite
  PUBLIC
    SQLITE_ENABLE_FTS5=1
  PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_DQS=0
    SQLITE_DEFAULT_FOREIGN_KEYS=1
    SQLITE_DEFAULT_WAL_SYNCHRONOUS=1
    SQLITE_OMIT_LOAD_EXTENSION=1
    SQLITE_OMIT_DEPRECATED=1
    SQLITE_USE_URI=0
    SQLITE_LIKE_DOESNT_MATCH_BLOBS=1)
# Match CEF's static CRT on Windows (/MT, /MTd).
set_property(TARGET veyra_sqlite PROPERTY
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
  target_compile_options(veyra_sqlite PRIVATE /W0)  # Third-party code.
endif()
veyra_harden_third_party(veyra_sqlite)
