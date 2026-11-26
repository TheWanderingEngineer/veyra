# Downloads, verifies (SHA-256) and builds zstd (compressor and decompressor) of the pinned zstd release as
# a static library: target `veyra_zstd`.
# Covers: SYNC-013 (docs/SYNC_PROTOCOL.md 3.2: clients compress record bodies of 512 bytes or more when that
# makes them smaller, and every client decompresses), BLD-005 (pinned, hash-verified)
#
# zstd 1.5.7 (BSD-3-Clause OR GPL-2.0; Veyra uses it under BSD-3-Clause). The SHA-256 below is the one
# published with the release (zstd-1.5.7.tar.gz.sha256) and was checked against the downloaded file.
# Only lib/common, lib/compress and lib/decompress are compiled (no legacy formats, no dictionary builder,
# no multithreading: zstdmt_compress.c, pool.c and threading.c stay out); the x86-64 assembly decoder is turned off (ZSTD_DISABLE_ASM) so the
# same C sources build with MSVC and clang.

set(VEYRA_ZSTD_VERSION "1.5.7")
set(VEYRA_ZSTD_SHA256 "eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3")

set(_zstd_name "zstd-${VEYRA_ZSTD_VERSION}")
set(_zstd_cache "${VEYRA_CEF_CACHE_DIR}/deps")
set(_zstd_archive "${_zstd_cache}/${_zstd_name}.tar.gz")
set(_zstd_dir "${_zstd_cache}/${_zstd_name}")

if(NOT EXISTS "${_zstd_dir}/lib/decompress/zstd_decompress.c" OR NOT EXISTS "${_zstd_dir}/lib/compress/zstd_compress.c")
  file(MAKE_DIRECTORY "${_zstd_cache}")
  if(NOT EXISTS "${_zstd_archive}")
    message(STATUS "Downloading zstd ${VEYRA_ZSTD_VERSION}")
    file(DOWNLOAD
      "https://github.com/facebook/zstd/releases/download/v${VEYRA_ZSTD_VERSION}/${_zstd_name}.tar.gz"
      "${_zstd_archive}.part"
      TLS_VERIFY ON
      EXPECTED_HASH SHA256=${VEYRA_ZSTD_SHA256}
      STATUS _dl)
    list(GET _dl 0 _dl_code)
    if(NOT _dl_code EQUAL 0)
      file(REMOVE "${_zstd_archive}.part")
      message(FATAL_ERROR "zstd download failed: ${_dl}")
    endif()
    file(RENAME "${_zstd_archive}.part" "${_zstd_archive}")
  else()
    file(SHA256 "${_zstd_archive}" _have)
    if(NOT _have STREQUAL VEYRA_ZSTD_SHA256)
      message(FATAL_ERROR "Cached zstd archive hash mismatch: ${_zstd_archive}")
    endif()
  endif()
  # Only the library sources (the archive also holds test symlinks Windows cannot create).
  file(ARCHIVE_EXTRACT INPUT "${_zstd_archive}" DESTINATION "${_zstd_cache}"
    PATTERNS "${_zstd_name}/lib/*" "${_zstd_name}/LICENSE")
endif()

add_library(veyra_zstd STATIC
  "${_zstd_dir}/lib/common/debug.c"
  "${_zstd_dir}/lib/common/entropy_common.c"
  "${_zstd_dir}/lib/common/error_private.c"
  "${_zstd_dir}/lib/common/fse_decompress.c"
  "${_zstd_dir}/lib/common/xxhash.c"
  "${_zstd_dir}/lib/common/zstd_common.c"
  "${_zstd_dir}/lib/compress/fse_compress.c"
  "${_zstd_dir}/lib/compress/hist.c"
  "${_zstd_dir}/lib/compress/huf_compress.c"
  "${_zstd_dir}/lib/compress/zstd_compress.c"
  "${_zstd_dir}/lib/compress/zstd_compress_literals.c"
  "${_zstd_dir}/lib/compress/zstd_compress_sequences.c"
  "${_zstd_dir}/lib/compress/zstd_compress_superblock.c"
  "${_zstd_dir}/lib/compress/zstd_double_fast.c"
  "${_zstd_dir}/lib/compress/zstd_fast.c"
  "${_zstd_dir}/lib/compress/zstd_lazy.c"
  "${_zstd_dir}/lib/compress/zstd_ldm.c"
  "${_zstd_dir}/lib/compress/zstd_opt.c"
  "${_zstd_dir}/lib/compress/zstd_preSplit.c"
  "${_zstd_dir}/lib/decompress/huf_decompress.c"
  "${_zstd_dir}/lib/decompress/zstd_ddict.c"
  "${_zstd_dir}/lib/decompress/zstd_decompress.c"
  "${_zstd_dir}/lib/decompress/zstd_decompress_block.c")
target_include_directories(veyra_zstd PUBLIC "${_zstd_dir}/lib")
target_compile_definitions(veyra_zstd PRIVATE ZSTD_DISABLE_ASM=1 ZSTD_LEGACY_SUPPORT=0)
set_property(TARGET veyra_zstd PROPERTY
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
  target_compile_options(veyra_zstd PRIVATE /W0)  # Third-party code.
else()
  target_compile_options(veyra_zstd PRIVATE -w)
endif()
veyra_harden_third_party(veyra_zstd)
