# Hashing rules for the pinned, locally built CEF distribution (ADR-0006, THREAT_MODEL R15, audit F1).
#
# One implementation for both sides, so they always compute the same values:
#   - cmake/FetchCEF.cmake checks a -DVEYRA_CEF_ROOT folder against the committed manifest
#     cmake/cef_local_build.cmake at configure time;
#   - tools/pin_local_cef.cmake (run by tools/pin_local_cef.ps1) writes that manifest after a rebuild.
#
# What is pinned:
#   - every file under Release/ and Resources/ (libcef.dll, chrome_elf.dll, bootstrap.exe, icudtl.dat,
#     the .pak files, ...), one SHA-256 each; extra or missing files are errors as well;
#   - the build-time sources Veyra compiles from the distribution (include/, libcef_dll/, cmake/,
#     tests/gtest/, CMakeLists.txt) as one digest over "<path> <sha256>" lines;
#   - the GN args the engine was built with (args.gn text, line endings normalised), with a few
#     rules the text must satisfy (official, non-debug, no DCHECKs, codecs on).

# Every file of |root| below the given top-level folders, as sorted paths relative to |root|.
function(_veyra_cef_files root out_var)
  set(_all "")
  foreach(_dir IN LISTS ARGN)
    if(IS_DIRECTORY "${root}/${_dir}")
      file(GLOB_RECURSE _files LIST_DIRECTORIES false RELATIVE "${root}" "${root}/${_dir}/*")
      list(APPEND _all ${_files})
    elseif(EXISTS "${root}/${_dir}")
      list(APPEND _all "${_dir}")
    endif()
  endforeach()
  list(SORT _all COMPARE STRING)
  set(${out_var} "${_all}" PARENT_SCOPE)
endfunction()

# SHA-256 of each of |files| (relative to |root|), in the same order, lower-case hex.
# On Windows one PowerShell Get-FileHash run (about 4x faster than file(SHA256) for the ~430 MB of a
# distribution); file(SHA256) elsewhere or when PowerShell fails. Same digest either way.
function(_veyra_cef_sha256_list root files out_var)
  set(_hashes "")
  list(LENGTH files _n)
  if(CMAKE_HOST_WIN32 AND _n GREATER 0)
    find_program(_veyra_powershell NAMES powershell.exe pwsh.exe)
    string(RANDOM LENGTH 12 _tag)
    if(CMAKE_PROJECT_NAME)
      set(_tmp "${CMAKE_BINARY_DIR}")
    else()
      set(_tmp "$ENV{TEMP}")
    endif()
    set(_list_file "${_tmp}/veyra_cef_hash_${_tag}.txt")
    set(_script "${_tmp}/veyra_cef_hash_${_tag}.ps1")
    list(JOIN files "\n" _text)
    file(WRITE "${_list_file}" "${_text}\n")
    file(WRITE "${_script}" "param([string] $Root, [string] $List)
$ErrorActionPreference = 'Stop'
Get-Content -LiteralPath $List -Encoding UTF8 | Where-Object { $_ } | ForEach-Object {
  (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $Root $_)).Hash.ToLowerInvariant()
}
")
    if(_veyra_powershell)
      execute_process(
        COMMAND "${_veyra_powershell}" -NoProfile -NonInteractive -ExecutionPolicy Bypass
          -File "${_script}" "${root}" "${_list_file}"
        OUTPUT_VARIABLE _out RESULT_VARIABLE _rc ERROR_QUIET)
      if(_rc EQUAL 0)
        string(STRIP "${_out}" _out)
        string(REPLACE "\r\n" "\n" _out "${_out}")
        string(REPLACE "\n" ";" _hashes "${_out}")
        list(LENGTH _hashes _m)
        if(NOT _m EQUAL _n)
          set(_hashes "")
        endif()
      endif()
    endif()
    file(REMOVE "${_list_file}" "${_script}")
  endif()
  if(_hashes STREQUAL "")
    foreach(_f IN LISTS files)
      file(SHA256 "${root}/${_f}" _h)
      list(APPEND _hashes "${_h}")
    endforeach()
  endif()
  set(${out_var} "${_hashes}" PARENT_SCOPE)
endfunction()

# Shipped binaries: a list of "<relative path>|<sha256>" entries.
function(veyra_cef_binary_hashes root out_var)
  _veyra_cef_files("${root}" _files Release Resources)
  _veyra_cef_sha256_list("${root}" "${_files}" _hashes)
  set(_entries "")
  foreach(_f _h IN ZIP_LISTS _files _hashes)
    list(APPEND _entries "${_f}|${_h}")
  endforeach()
  set(${out_var} "${_entries}" PARENT_SCOPE)
endfunction()

# Build-time sources: one SHA-256 over "<relative path> <sha256>\n" lines (sorted by path).
function(veyra_cef_source_digest root out_var)
  _veyra_cef_files("${root}" _files include libcef_dll cmake tests/gtest CMakeLists.txt)
  _veyra_cef_sha256_list("${root}" "${_files}" _hashes)
  set(_lines "")
  foreach(_f _h IN ZIP_LISTS _files _hashes)
    string(APPEND _lines "${_f} ${_h}\n")
  endforeach()
  list(LENGTH _files _n)
  if(_n EQUAL 0)
    set(${out_var} "" PARENT_SCOPE)
  else()
    string(SHA256 _digest "${_lines}")
    set(${out_var} "${_digest}" PARENT_SCOPE)
  endif()
endfunction()

# args.gn text with CRLF -> LF, trailing blanks of each line and surrounding blank lines removed,
# ending in exactly one newline.
function(veyra_cef_normalize_args text out_var)
  string(REPLACE "\r\n" "\n" _t "${text}")
  string(REPLACE "\r" "\n" _t "${_t}")
  string(REGEX REPLACE "[ \t]+\n" "\n" _t "${_t}")
  string(STRIP "${_t}" _t)
  set(${out_var} "${_t}\n" PARENT_SCOPE)
endfunction()

function(veyra_cef_args_sha256 text out_var)
  veyra_cef_normalize_args("${text}" _t)
  string(SHA256 _h "${_t}")
  set(${out_var} "${_h}" PARENT_SCOPE)
endfunction()

# Rules for the engine's GN args. Sets |out_var| to an error text, or to "" when the args are fine.
function(veyra_cef_check_args text out_var)
  veyra_cef_normalize_args("${text}" _t)
  set(_errors "")
  # Required: an official, optimised, non-component build with the codecs ADR-0006 is about.
  foreach(_req IN ITEMS "is_official_build=true" "is_debug=false" "is_component_build=false"
                        "proprietary_codecs=true" "ffmpeg_branding=\"Chrome\"")
    string(REGEX MATCH "(^|\n)[ \t]*${_req}[ \t]*(\n|$)" _m "${_t}")
    if(NOT _m)
      list(APPEND _errors "missing '${_req}'")
    endif()
  endforeach()
  # Forbidden: debug checks and switches that weaken a shipped engine.
  foreach(_bad IN ITEMS "dcheck_always_on=true" "is_asan=true" "is_ubsan=true"
                        "enable_iterator_debugging=true")
    string(REGEX MATCH "(^|\n)[ \t]*${_bad}[ \t]*(\n|$)" _m "${_t}")
    if(_m)
      list(APPEND _errors "has '${_bad}'")
    endif()
  endforeach()
  list(JOIN _errors "; " _msg)
  set(${out_var} "${_msg}" PARENT_SCOPE)
endfunction()

# The args.gn next to a distribution made by CEF's make_distrib: <src>/cef/binary_distrib/<name> ->
# <src>/out/Release_GN_<arch>/args.gn. Sets |out_var| to "" when not found.
function(veyra_cef_find_args_gn root out_var)
  set(_found "")
  get_filename_component(_src "${root}/../../.." ABSOLUTE)
  foreach(_cand IN ITEMS "${root}/args.gn" "${_src}/out/Release_GN_x64/args.gn" "${_src}/out/Release_GN_arm64/args.gn")
    if(EXISTS "${_cand}")
      set(_found "${_cand}")
      break()
    endif()
  endforeach()
  set(${out_var} "${_found}" PARENT_SCOPE)
endfunction()
