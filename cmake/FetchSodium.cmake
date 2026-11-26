# Downloads, verifies (SHA-256) and builds the pinned libsodium release from source as a static
# library: target `veyra_sodium` (sync and password crypto, app/services/crypto/crypto.h).
# Covers: SYNC-030 (libsodium primitives only), BLD-005 (pinned, hash-verified dependencies)
#
# libsodium 1.0.22 (ISC licence). Pinning check (2026-11-26): the tarball from
# download.libsodium.org and the GitHub release asset (1.0.22-RELEASE) are byte-identical, and the
# release's minisign signature (libsodium-1.0.22.tar.gz.minisig) verifies with the project's
# published key RWQf6LRCGA9i53mlYecO4IzT51TGPpvWucNSCh1CBM0QTaLn73Y7GFO3; the SHA-256 below was taken
# from that verified file.
#
# Build: every .c file under src/libsodium (the same list as the project's own MSVC solution and
# build.zig, which also compile all of them; files for other CPUs compile to nothing). No assembly
# (.S) files: the portable C and intrinsics code paths are used, with runtime CPU dispatch on x64.
# The defines follow the project's MSVC build (builds/msvc) on Windows and build.zig's macOS target on
# macOS. version.h is the pre-generated builds/msvc/version.h, as build.zig does.

set(VEYRA_SODIUM_VERSION "1.0.22")
set(VEYRA_SODIUM_SHA256 "adbdd8f16149e81ac6078a03aca6fc03b592b89ef7b5ed83841c086191be3349")

set(_sodium_name "libsodium-${VEYRA_SODIUM_VERSION}")
# Reuse the dependency cache next to the CEF distributions.
set(_sodium_cache "${VEYRA_CEF_CACHE_DIR}/deps")
set(_sodium_archive "${_sodium_cache}/${_sodium_name}.tar.gz")
set(_sodium_dir "${_sodium_cache}/${_sodium_name}")
set(_sodium_src "${_sodium_dir}/src/libsodium")

if(NOT EXISTS "${_sodium_src}/include/sodium/version.h")
  file(MAKE_DIRECTORY "${_sodium_cache}")
  if(NOT EXISTS "${_sodium_archive}")
    message(STATUS "Downloading libsodium ${VEYRA_SODIUM_VERSION}")
    file(DOWNLOAD
      "https://download.libsodium.org/libsodium/releases/${_sodium_name}.tar.gz"
      "${_sodium_archive}.part"
      TLS_VERIFY ON
      EXPECTED_HASH SHA256=${VEYRA_SODIUM_SHA256}
      STATUS _dl)
    list(GET _dl 0 _dl_code)
    if(NOT _dl_code EQUAL 0)
      file(REMOVE "${_sodium_archive}.part")
      message(FATAL_ERROR "libsodium download failed: ${_dl}")
    endif()
    file(RENAME "${_sodium_archive}.part" "${_sodium_archive}")
  else()
    file(SHA256 "${_sodium_archive}" _have)
    if(NOT _have STREQUAL VEYRA_SODIUM_SHA256)
      message(FATAL_ERROR "Cached libsodium archive hash mismatch: ${_sodium_archive}")
    endif()
  endif()
  file(ARCHIVE_EXTRACT INPUT "${_sodium_archive}" DESTINATION "${_sodium_cache}"
    PATTERNS "${_sodium_name}/src/libsodium/*" "${_sodium_name}/builds/msvc/version.h"
             "${_sodium_name}/LICENSE")
  file(COPY_FILE "${_sodium_dir}/builds/msvc/version.h" "${_sodium_src}/include/sodium/version.h")
endif()

file(GLOB_RECURSE _sodium_sources "${_sodium_src}/*.c")
list(LENGTH _sodium_sources _sodium_count)
if(_sodium_count LESS 100)
  message(FATAL_ERROR "libsodium sources incomplete in ${_sodium_src} (delete it to re-extract)")
endif()

add_library(veyra_sodium STATIC ${_sodium_sources})
target_include_directories(veyra_sodium
  PUBLIC "${_sodium_src}/include"
  PRIVATE "${_sodium_src}/include/sodium")
# SODIUM_STATIC: no dllimport in sodium/export.h (static library on every platform).
target_compile_definitions(veyra_sodium PUBLIC SODIUM_STATIC=1)
if(MSVC)
  # builds/msvc/properties/Common.props
  target_compile_definitions(veyra_sodium PRIVATE
    inline=__inline NATIVE_LITTLE_ENDIAN=1 _CRT_SECURE_NO_WARNINGS=1)
  target_compile_options(veyra_sodium PRIVATE /W0)  # Third-party code.
elseif(APPLE)
  # build.zig, macOS target (arm64 and x86_64 are both little-endian). HAVE_ARMCRYPTO is left out:
  # it only enables the AES-GCM/AEGIS code paths, which Veyra does not use.
  target_compile_definitions(veyra_sodium PRIVATE
    _GNU_SOURCE=1 CONFIGURED=1 NATIVE_LITTLE_ENDIAN=1
    HAVE_ATOMIC_OPS=1 HAVE_C11_MEMORY_FENCES=1 HAVE_GCC_MEMORY_FENCES=1 HAVE_INLINE_ASM=1
    HAVE_INTTYPES_H=1 HAVE_STDINT_H=1 HAVE_TI_MODE=1
    ASM_HIDE_SYMBOL=.private_extern TLS=_Thread_local
    HAVE_ARC4RANDOM=1 HAVE_ARC4RANDOM_BUF=1 HAVE_CATCHABLE_ABRT=1 HAVE_CATCHABLE_SEGV=1
    HAVE_CLOCK_GETTIME=1 HAVE_GETENTROPY=1 HAVE_GETPID=1 HAVE_MADVISE=1 HAVE_MEMSET_S=1
    HAVE_MLOCK=1 HAVE_MMAP=1 HAVE_MPROTECT=1 HAVE_NANOSLEEP=1 HAVE_POSIX_MEMALIGN=1
    HAVE_PTHREAD=1 HAVE_PTHREAD_PRIO_INHERIT=1 HAVE_RAISE=1 HAVE_SYSCONF=1 HAVE_SYS_MMAN_H=1
    HAVE_SYS_PARAM_H=1 HAVE_SYS_RANDOM_H=1 HAVE_WEAK_SYMBOLS=1)
  target_compile_options(veyra_sodium PRIVATE
    -w -fvisibility=hidden -fno-strict-aliasing -fno-strict-overflow -fwrapv
    -flax-vector-conversions)
else()
  message(FATAL_ERROR "cmake/FetchSodium.cmake: unsupported platform")
endif()
# Match CEF's static CRT on Windows (/MT, /MTd).
set_property(TARGET veyra_sodium PROPERTY
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
veyra_harden_third_party(veyra_sodium)
