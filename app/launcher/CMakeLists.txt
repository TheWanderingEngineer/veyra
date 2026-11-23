# Veyra launcher / installer / uninstaller (Windows only; PLT-006, UPD-001,
# UPD-004, OSW-009, ADR-0004). A small executable without CEF:
#   - installed as <install root>\veyra.exe (Start-menu target): applies a
#     staged update, rolls back a crash-looping version, starts the browser
#     from app\<version>\;
#   - with a package appended (veyra-setup-<version>.exe, built by
#     veyra_release_tool make-installer): per-user installer;
#   - --uninstall: per-user uninstaller (keeps user data unless asked).
# The build output is veyra_launcher.exe next to veyra.exe (the CEF
# bootstrap); packaging renames it (tools/release/package.ps1).

if(NOT OS_WINDOWS)
  return()
endif()

add_executable(veyra_launcher WIN32
  launcher_win.cc
  launcher.h
  installer_win.cc
  "${CMAKE_SOURCE_DIR}/app/platform/update_platform.h"
  "${CMAKE_SOURCE_DIR}/app/platform/win/update_platform_win.cc"
  # Default Apps registration, AppUserModelID (OSW-009, ONB-003, OSW-006).
  "${CMAKE_SOURCE_DIR}/app/platform/shell_integration.h"
  "${CMAKE_SOURCE_DIR}/app/platform/win/shell_integration_win.cc"
  "${CMAKE_SOURCE_DIR}/app/services/shell/shell_registration.h"
  "${CMAKE_SOURCE_DIR}/app/services/shell/shell_registration.cc")
SET_EXECUTABLE_TARGET_PROPERTIES(veyra_launcher)
veyra_target_options(veyra_launcher)
target_include_directories(veyra_launcher PRIVATE "${CMAKE_SOURCE_DIR}" "${VEYRA_GENERATED_DIR}")
# delayimp: CEF's executable link flags delay-load system DLLs.
target_link_libraries(veyra_launcher veyra_update_core advapi32 shell32 ole32 user32 delayimp)
set_target_properties(veyra_launcher PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app/$<CONFIG>")

# Manifest: asInvoker (never elevate: Windows would otherwise treat
# "veyra-setup-*.exe" as an installer and ask for admin rights, PLT-006),
# per-monitor DPI awareness, Windows 10/11 compatibility. Then the same Fold
# icon as veyra.exe (THM-012) and a Veyra version resource (LIC-002).
add_custom_command(TARGET veyra_launcher POST_BUILD
  COMMAND mt.exe -nologo -manifest "${CMAKE_CURRENT_SOURCE_DIR}/veyra_launcher.manifest"
          "-outputresource:$<TARGET_FILE:veyra_launcher>;#1"
  COMMAND $<TARGET_FILE:veyra_set_icon> "$<TARGET_FILE:veyra_launcher>"
          --version-info "${PROJECT_VERSION}" "Veyra" "veyra_launcher.exe"
          "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-small-16.png"
          "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-small-32.png"
          "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-flat-256.png"
  COMMENT "Applying Veyra icon to veyra_launcher.exe"
  VERBATIM)
add_dependencies(veyra_launcher veyra_set_icon)
