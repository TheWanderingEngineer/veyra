# Warnings-as-errors and binary hardening for Veyra's own targets.
# Covers: BLD-006 (warnings are errors), BLD-007 (release hardening)
#
# veyra_target_options(<target> [NO_LINK])
#   Call after the target is created (and after CEF's SET_*_TARGET_PROPERTIES,
#   which already adds /W4 /WX with CEF's justified exceptions on MSVC and
#   -Wall -Wextra -Werror on Clang). This function makes the warning policy
#   explicit for every Veyra target, including the few that do not use CEF's
#   macros, and adds the hardening flags CEF's defaults leave out:
#
#   MSVC (Windows):
#     compile  /W4 /WX            warning level 4, warnings are errors (/W4 only
#                                 if CEF did not set it, so CEF's /wd exceptions
#                                 keep working)
#              /GS                stack buffer security checks (MSVC default, explicit)
#              /guard:cf          Control Flow Guard instrumentation
#     link     /WX                linker warnings are errors (except LNK4199, see below)
#              /DYNAMICBASE       ASLR
#              /HIGHENTROPYVA     64-bit (high-entropy) ASLR
#              /NXCOMPAT          DEP
#              /guard:cf          Control Flow Guard tables
#              /CETCOMPAT         CET shadow stack compatible (x64 only)
#   Clang (macOS):
#     compile  -Werror (CEF already adds -Wall -Wextra and its -Wno- exceptions;
#              -Wall -Wextra only for targets without CEF's flags),
#              -fstack-protector-strong,
#              -fthreadsafe-statics (undoes CEF's -fno-threadsafe-statics),
#              -fmacro-prefix-map (source-relative __FILE__, like /d1trimfile)
#     Hardened Runtime is a code-signing option (codesign --options runtime),
#     applied when the app is signed for release; see docs/RELEASE.md.
#
#   NO_LINK: static libraries (no linker step of their own).
#
# Third-party code (SQLite, Monocypher, miniz, CEF's wrapper, gtest) keeps its
# own warning level; it only gets the code-generation hardening flags through
# veyra_harden_third_party(), never /WX.
#
# tests/security/check_hardening.ps1 verifies the result in the PE headers.

function(veyra_target_options target)
  cmake_parse_arguments(VTO "NO_LINK" "" "" ${ARGN})
  get_target_property(_opts ${target} COMPILE_OPTIONS)
  if(NOT _opts)
    set(_opts "")
  endif()
  if(MSVC)
    if(NOT _opts MATCHES "/W4")
      target_compile_options(${target} PRIVATE /W4)
    endif()
    target_compile_options(${target} PRIVATE /WX /GS /guard:cf)
    # __FILE__ (every LOG line, and strings in the shipped binaries) relative
    # to the source tree: no "C:\Users\<developer>\..." in veyra.dll or in a
    # user's veyra_debug.log (REL-007; 2026-11-25 audit, F4).
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}/" _veyra_src_native)
    target_compile_options(${target} PRIVATE "/d1trimfile:${_veyra_src_native}")
    if(NOT VTO_NO_LINK)
      # /IGNORE:4199 (justified exception): CEF's shared /DELAYLOAD list
      # names DLLs a given target may not import ("no imports found").
      target_link_options(${target} PRIVATE
        /WX /IGNORE:4199 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf)
      if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64")
        target_link_options(${target} PRIVATE /CETCOMPAT)
      endif()
    endif()
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    if(NOT _opts MATCHES "-Wextra")
      target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
    target_compile_options(${target} PRIVATE -Werror -fstack-protector-strong)
    # __FILE__ relative to the source tree, like /d1trimfile on Windows: no
    # "/Users/<developer>/..." in the binaries or in veyra_debug.log (REL-007).
    target_compile_options(${target} PRIVATE "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")
    # CEF's macOS flags turn thread-safe statics off (-fno-threadsafe-statics,
    # a Chromium convention). Veyra's code relies on them (function-local
    # statics reached from db/file/worker threads), as it gets them on
    # Windows (MSVC default), so they are back on for Veyra's own targets.
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-fthreadsafe-statics>)
  endif()
endfunction()

# Code-generation hardening for third-party static libraries linked into
# Veyra's binaries (no warning flags: their warnings are not ours to fix).
function(veyra_harden_third_party target)
  if(NOT TARGET ${target})
    return()
  endif()
  if(MSVC)
    target_compile_options(${target} PRIVATE /GS /guard:cf)
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${target} PRIVATE -fstack-protector-strong)
  endif()
endfunction()
