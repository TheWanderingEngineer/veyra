# Veyra browser application.

set(VEYRA_CORE_SRCS
  core/alloy_menu.cc
  core/alloy_menu.h
  core/bookmarks_bar.cc
  core/bookmarks_bar.h
  core/bookmarks_bar_view.cc
  core/bookmarks_bar_view.h
  core/devtools_call.cc
  core/devtools_call.h
  core/error_pages.cc
  core/error_pages.h
  core/extension_agent.cc
  core/extension_agent.h
  core/extension_popup.cc
  core/extension_popup.h
  core/extension_registry.cc
  core/extension_registry.h
  core/find_bar.cc
  core/find_bar.h
  core/find_in_page.cc
  core/find_in_page.h
  core/gpu_crashes.cc
  core/gpu_crashes.h
  core/internal_pages.cc
  core/internal_pages.h
  core/link_click_renderer.cc
  core/link_click_renderer.h
  core/link_preview.cc
  core/link_preview.h
  core/link_preview_renderer.cc
  core/link_preview_renderer.h
  core/link_open_rules.cc
  core/link_open_rules.h
  core/media_commands.cc
  core/media_commands.h
  core/media_devices_renderer.cc
  core/media_devices_renderer.h
  core/notice_bar.cc
  core/notice_bar.h
  core/page_basics.cc
  core/page_basics.h
  core/page_canvas.cc
  core/page_canvas.h
  core/palette_window.cc
  core/palette_window.h
  core/perf_markers.cc
  core/perf_markers.h
  core/private_browsing.cc
  core/private_browsing.h
  core/profile_files.cc
  core/profile_files.h
  core/profile_hub.cc
  core/profile_hub.h
  core/profile_picker.cc
  core/profile_picker.h
  core/settings.cc
  core/settings.h
  core/tab_browser.cc
  core/tab_browser.h
  core/tabs/split_pairs.cc
  core/tabs/split_pairs.h
  core/tabs/tab_strip_model.cc
  core/tabs/tab_strip_model.h
  core/tabs/tab_audio.cc
  core/tabs/tab_audio.h
  core/tabs/nav_history.cc
  core/tabs/nav_history.h
  core/tabs/tab_sleep.cc
  core/tabs/tab_sleep.h
  core/tabs/tab_preview.cc
  core/tabs/tab_preview.h
  core/tabs/tab_undo.cc
  core/tabs/tab_undo.h
  core/tabs/ghost_tabs.cc
  core/tabs/ghost_tabs.h
  core/tabs/smart_title.cc
  core/tabs/smart_title.h
  core/tab_audio_renderer.cc
  core/tab_audio_renderer.h
  core/test_hooks.cc
  core/test_hooks.h
  core/ui_scheme.cc
  core/ui_scheme.h
  core/url_input.cc
  core/url_input.h
  core/veyra_app.cc
  core/veyra_app.h
  core/veyra_window.cc
  core/veyra_window.h
  core/veyra_window_audio.cc
  core/veyra_window_bookmarks_bar.cc
  core/veyra_window_commands.cc
  core/veyra_window_errors.cc
  core/veyra_window_find.cc
  core/veyra_window_extensions.cc
  core/veyra_window_frame.cc
  core/veyra_window_autohide.cc
  core/veyra_window_links.cc
  core/veyra_window_nav.cc
  core/veyra_window_memory.cc
  core/veyra_window_mirror.cc
  core/veyra_window_page.cc
  core/veyra_window_preview.cc
  core/veyra_window_split.cc
  core/veyra_window_screenshot.cc
  core/veyra_window_wheel.cc
  core/veyra_window_notices.cc
  core/veyra_window_tabs.cc
  core/veyra_window_tabsplus.cc
  core/veyra_window_undo.cc
  core/veyra_window_ghost.cc
  core/veyra_window_macnative.cc
  core/veyra_window_shortcuts.cc
  core/veyra_window_spaces.cc
  core/window_layout.cc
  core/window_layout.h
  platform/memory_pressure.h
  platform/network_status.h
  platform/popup_window.h
  platform/paths.h
  platform/shell_integration.h
  platform/split_host.h
  platform/tab_host.h
  platform/thumbnail.h
  platform/update_platform.h
  platform/window_frame.h
  )
# Features and services are picked up automatically (app/features/feature.h
# describes the layout), so parallel feature work never edits this file.
file(GLOB_RECURSE VEYRA_FEATURE_SRCS CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/features/*.cc"
  "${CMAKE_CURRENT_SOURCE_DIR}/features/*.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/services/*.cc"
  "${CMAKE_CURRENT_SOURCE_DIR}/services/*.h")
list(FILTER VEYRA_FEATURE_SRCS EXCLUDE REGEX "_selftest\\.(cc|h)$")
list(APPEND VEYRA_CORE_SRCS ${VEYRA_FEATURE_SRCS})
# Features' and services' Objective-C++ code: features/**/*_mac.mm and services/**/*_mac.mm, macOS only.
if(OS_MAC)
  file(GLOB_RECURSE VEYRA_FEATURE_SRCS_MAC CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/features/*_mac.mm"
    "${CMAKE_CURRENT_SOURCE_DIR}/services/*_mac.mm")
  list(APPEND VEYRA_CORE_SRCS ${VEYRA_FEATURE_SRCS_MAC})
endif()

# Self-tests and test helpers (SEC-003, THREAT_MODEL R16, audit 2026-11-25 F7): compiled only with
# VEYRA_TEST_HOOKS (the win-x64-dev / *-debug presets). Release builds contain none of them, and the
# code that reads their switches is inside "#if VEYRA_TEST_HOOKS" (tests/security/check_test_code.ps1
# checks both: the sources and a built veyra.dll). Every file named *_selftest.cc / *_selftest.h is
# test code, also new ones under features/.
if(VEYRA_TEST_HOOKS)
  file(GLOB VEYRA_CORE_TEST_SRCS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/core/*_selftest.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/core/*_selftest.h")
  file(GLOB_RECURSE VEYRA_FEATURE_TEST_SRCS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/features/*_selftest.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/features/*_selftest.h")
  list(APPEND VEYRA_CORE_SRCS ${VEYRA_CORE_TEST_SRCS} ${VEYRA_FEATURE_TEST_SRCS}
    core/test_fixtures.cc
    core/test_fixtures.h
    platform/page_test.h)
endif()
set(VEYRA_PLATFORM_SRCS_WINDOWS
  main_win.cc
  platform/win/clipboard_win.cc
  platform/win/memory_pressure_win.cc
  platform/win/network_status_win.cc
  platform/win/popup_window_win.cc
  platform/win/paths_win.cc
  platform/win/shell_integration_win.cc
  platform/win/tab_close_guard_win.cc
  platform/win/tab_close_guard_win.h
  platform/win/split_host_win.cc
  platform/win/tab_host_win.cc
  platform/win/thumbnail_win.cc
  platform/win/update_platform_win.cc
  platform/win/window_frame_win.cc
  )
set(VEYRA_PLATFORM_SRCS_MAC
  main_mac.mm
  platform/mac/clipboard_mac.mm
  platform/mac/memory_pressure_mac.mm
  platform/mac/network_status_mac.mm
  platform/mac/popup_window_mac.mm
  platform/mac/paths_mac.mm
  platform/mac/shell_integration_mac.mm
  platform/mac/split_host_mac.mm
  platform/mac/tab_host_mac.mm
  platform/mac/thumbnail_mac.mm
  platform/mac/update_platform_mac.mm
  platform/mac/window_frame_mac.mm
  )
if(VEYRA_TEST_HOOKS)
  # Synthetic input and window listing for the self-tests (platform/page_test.h).
  list(APPEND VEYRA_PLATFORM_SRCS_WINDOWS platform/win/page_test_win.cc)
  list(APPEND VEYRA_PLATFORM_SRCS_MAC platform/mac/page_test_mac.mm)
endif()
APPEND_PLATFORM_SOURCES(VEYRA_PLATFORM_SRCS)

set(VEYRA_SRCS ${VEYRA_CORE_SRCS} ${VEYRA_PLATFORM_SRCS})

set(CEF_TARGET "veyra")
SET_CEF_TARGET_OUT_DIR()

# Built internal UI bundle (ui/dist) is copied next to the binaries.
set(VEYRA_UI_DIST "${CMAKE_SOURCE_DIR}/ui/dist")
if(NOT EXISTS "${VEYRA_UI_DIST}/index.html")
  message(WARNING "ui/dist not found - run 'npm ci && npm run build' in ui/ (tools/build.ps1 does this). Using a placeholder page.")
  set(VEYRA_UI_DIST "${CMAKE_CURRENT_BINARY_DIR}/ui-placeholder")
  file(WRITE "${VEYRA_UI_DIST}/index.html"
    "<!doctype html><meta charset=utf-8><title>Veyra</title><p>UI bundle missing. Build ui/ first.</p>")
endif()

# ---------------------------------------------------------------- Windows ---
if(OS_WINDOWS)
  ADD_LOGICAL_TARGET("libcef_lib" "${CEF_LIB_DEBUG}" "${CEF_LIB_RELEASE}")

  # veyra.dll holds all logic; veyra.exe is CEF's bootstrap.exe, which loads it
  # and provides Chromium sandbox support (SEC-001).
  add_library(${CEF_TARGET} SHARED ${VEYRA_SRCS})
  SET_LIBRARY_TARGET_PROPERTIES(${CEF_TARGET})
  veyra_target_options(${CEF_TARGET})
  target_include_directories(${CEF_TARGET} PRIVATE "${CMAKE_SOURCE_DIR}" "${CEF_ROOT}" "${VEYRA_GENERATED_DIR}")
  add_dependencies(${CEF_TARGET} libcef_dll_wrapper)
  target_link_libraries(${CEF_TARGET} libcef_lib libcef_dll_wrapper veyra_sqlite veyra_sodium veyra_zstd veyra_update_deps veyra_shields_rust ${CEF_STANDARD_LIBS} shell32 ole32 crypt32)
  add_dependencies(${CEF_TARGET} veyra_shields_rust_build)

  COPY_SINGLE_FILE(${CEF_TARGET} "${CEF_BINARY_DIR}/bootstrap.exe" "${CEF_TARGET_OUT_DIR}/veyra.exe")

  # Brand veyra.exe with the Fold icon (THM-012). The small variant is drawn
  # for 16-32 px; the flat glyph covers larger sizes. --version-info replaces
  # bootstrap.exe's "CEF Bootstrap Application" version resource, the name
  # Task Manager and Explorer show (LIC-002).
  add_executable(veyra_set_icon "${CMAKE_SOURCE_DIR}/tools/win/set_exe_icon.cc")
  set_target_properties(veyra_set_icon PROPERTIES WIN32_EXECUTABLE FALSE)
  veyra_target_options(veyra_set_icon)
  add_dependencies(${CEF_TARGET} veyra_set_icon)
  set(VEYRA_ICON_PNGS
    "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-small-16.png"
    "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-small-32.png"
    "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-flat-256.png")
  add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
    COMMAND $<TARGET_FILE:veyra_set_icon> "${CEF_TARGET_OUT_DIR}/veyra.exe"
            --version-info "${PROJECT_VERSION}" "Veyra" "veyra.exe" ${VEYRA_ICON_PNGS}
    # Sandboxed (LPAC) utility processes must be able to read the executable
    # even if it does not inherit the folder ACL (seen on a D:\ build).
    COMMAND icacls "${CEF_TARGET_OUT_DIR}/veyra.exe" /grant "*S-1-15-2-2:(RX)"
    COMMENT "Applying Veyra icon to veyra.exe"
    VERBATIM)
  COPY_FILES("${CEF_TARGET}" "${CEF_BINARY_FILES}" "${CEF_BINARY_DIR}" "${CEF_TARGET_OUT_DIR}")
  COPY_FILES("${CEF_TARGET}" "${CEF_RESOURCE_FILES}" "${CEF_RESOURCE_DIR}" "${CEF_TARGET_OUT_DIR}")

  # "Chromium" -> "Veyra" in the copied locale packs (LIC-002, KNOWN_GAPS #12;
  # app/services/branding/pak_rebrand.h). Runs after the copy above.
  add_executable(veyra_brand_paks "${CMAKE_SOURCE_DIR}/tools/brand_paks.cc"
                                  "${CMAKE_SOURCE_DIR}/app/services/branding/pak_rebrand.cc")
  target_include_directories(veyra_brand_paks PRIVATE "${CMAKE_SOURCE_DIR}")
  target_compile_features(veyra_brand_paks PRIVATE cxx_std_20)
  target_compile_options(veyra_brand_paks PRIVATE /EHsc)  # <filesystem> / <fstream> need unwind semantics
  set_target_properties(veyra_brand_paks PROPERTIES WIN32_EXECUTABLE FALSE)
  veyra_target_options(veyra_brand_paks)
  add_dependencies(${CEF_TARGET} veyra_brand_paks)
  add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
    COMMAND $<TARGET_FILE:veyra_brand_paks> "${CEF_TARGET_OUT_DIR}/locales"
    COMMENT "Putting Veyra's name into the locale packs"
    VERBATIM)

  # The UI bundle is copied by its own target, so a UI-only change reaches the
  # output without relinking veyra.dll.
  file(GLOB_RECURSE VEYRA_UI_FILES CONFIGURE_DEPENDS "${VEYRA_UI_DIST}/*")
  set(_ui_stamp "${CMAKE_CURRENT_BINARY_DIR}/ui-copy.stamp")
  add_custom_command(OUTPUT "${_ui_stamp}"
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${CEF_TARGET_OUT_DIR}/resources/ui"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${VEYRA_UI_DIST}" "${CEF_TARGET_OUT_DIR}/resources/ui"
    COMMAND ${CMAKE_COMMAND} -E touch "${_ui_stamp}"
    DEPENDS ${VEYRA_UI_FILES}
    COMMENT "Copying internal UI bundle"
    VERBATIM)
  add_custom_target(veyra_ui_copy ALL DEPENDS "${_ui_stamp}")
  add_dependencies(veyra_ui_copy ${CEF_TARGET})

  # Shields: bundled filter-list snapshot (SHLD-003, LIC-005 attribution in
  # THIRD_PARTY_NOTICES.md), copied by its own target like the UI bundle.
  set(VEYRA_SHIELDS_RESOURCES "${CMAKE_SOURCE_DIR}/resources/shields")
  file(GLOB_RECURSE VEYRA_SHIELDS_FILES CONFIGURE_DEPENDS "${VEYRA_SHIELDS_RESOURCES}/*")
  set(_shields_stamp "${CMAKE_CURRENT_BINARY_DIR}/shields-copy.stamp")
  add_custom_command(OUTPUT "${_shields_stamp}"
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${CEF_TARGET_OUT_DIR}/resources/shields"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${VEYRA_SHIELDS_RESOURCES}" "${CEF_TARGET_OUT_DIR}/resources/shields"
    COMMAND ${CMAKE_COMMAND} -E touch "${_shields_stamp}"
    DEPENDS ${VEYRA_SHIELDS_FILES}
    COMMENT "Copying Shields filter lists"
    VERBATIM)
  add_custom_target(veyra_shields_copy ALL DEPENDS "${_shields_stamp}")
  add_dependencies(veyra_shields_copy ${CEF_TARGET})

  # Browser-only VPN engine (docs/bridge/vpn_engine.md) next to veyra.exe, packaged with it; the test peer +
  # benchmark only in test builds (tools/release/package.ps1 excludes it anyway). copy_if_different on every
  # build: an engine-only change reaches the output without relinking veyra.dll.
  set(_vpn_copy COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VEYRA_VPN_ENGINE_BIN}" "${CEF_TARGET_OUT_DIR}/veyra-vpn.exe")
  if(VEYRA_VPN_TESTPEER_BIN)
    list(APPEND _vpn_copy COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VEYRA_VPN_TESTPEER_BIN}" "${CEF_TARGET_OUT_DIR}/veyra-vpn-testpeer.exe")
  endif()
  add_custom_target(veyra_vpn_copy ALL ${_vpn_copy} COMMENT "Copying the VPN engine" VERBATIM)
  add_dependencies(veyra_vpn_copy veyra_vpn_engine_build ${CEF_TARGET})

  add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CEF_TARGET_OUT_DIR}/resources/icons"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-small-16.png" "${CEF_TARGET_OUT_DIR}/resources/icons/icon-16.png"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-small-32.png" "${CEF_TARGET_OUT_DIR}/resources/icons/icon-32.png"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/branding/png/icon-fold-flat-256.png" "${CEF_TARGET_OUT_DIR}/resources/icons/icon-256.png"
    COMMENT "Copying icons"
    VERBATIM)
  # SES-010: local crash reports (Crashpad); no upload URL. Must sit next to
  # the executable (docs/DIAGNOSTICS.md). Removed again when turned off.
  if(VEYRA_CRASH_REPORTS)
    add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/resources/crash_reporter.cfg" "${CEF_TARGET_OUT_DIR}/crash_reporter.cfg"
      COMMENT "Copying crash_reporter.cfg"
      VERBATIM)
  else()
    add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E rm -f "${CEF_TARGET_OUT_DIR}/crash_reporter.cfg"
      VERBATIM)
  endif()

  # LPAC ACLs required by the Windows sandbox.
  SET_LPAC_ACLS("${CEF_TARGET}")
endif()

# ------------------------------------------------------------------ macOS ---
# Veyra.app with the five CEF helper bundles (cefsimple layout). The core and
# the platform layer are compiled once (veyra_core_objects) and linked into the
# app and every helper: the helpers need VeyraApp for the renderer side of the
# UI bridge, and compiling the core six times took most of a Mac build.
if(OS_MAC)
  set(CEF_HELPER_TARGET "veyra_Helper")
  set(CEF_HELPER_OUTPUT_NAME "Veyra Helper")
  set(CEF_APP "${CEF_TARGET_OUT_DIR}/Veyra.app")

  list(APPEND CEF_COMPILER_FLAGS -fobjc-arc)

  set(EXECUTABLE_NAME "Veyra")
  set(PRODUCT_NAME "Veyra")
  set(VERSION_SHORT "${PROJECT_VERSION}")  # CFBundleShortVersionString / CFBundleVersion
  set(VEYRA_MAC_RESOURCES
    mac/Info.plist.in
    mac/veyra.icns
    mac/English.lproj/InfoPlist.strings
    )

  set(VEYRA_CORE_OBJECT_SRCS ${VEYRA_SRCS})
  list(REMOVE_ITEM VEYRA_CORE_OBJECT_SRCS main_mac.mm)
  add_library(veyra_core_objects OBJECT ${VEYRA_CORE_OBJECT_SRCS})
  SET_LIBRARY_TARGET_PROPERTIES(veyra_core_objects)
  veyra_target_options(veyra_core_objects NO_LINK)
  target_include_directories(veyra_core_objects PRIVATE "${CMAKE_SOURCE_DIR}" "${CEF_ROOT}" "${VEYRA_GENERATED_DIR}")
  # Usage requirements (include paths, defines) of the libraries the core
  # uses; whoever links the objects links these too.
  target_link_libraries(veyra_core_objects PUBLIC libcef_dll_wrapper veyra_sqlite veyra_sodium veyra_zstd veyra_update_deps veyra_shields_rust)
  add_dependencies(veyra_core_objects libcef_dll_wrapper veyra_shields_rust_build)
  # AudioToolbox / CoreAudio: the ambient player's and the UI sounds' output
  # (app/services/audio/coreaudio_output_mac.cc); Network: the offline
  # indicator's path monitor (platform/mac/network_status_mac.mm); QuartzCore:
  # the extension popup's rounded layer (platform/mac/popup_window_mac.mm); Security: the OS keystore
  # (app/services/crypto/keystore_mac.mm, Keychain).
  set(VEYRA_MAC_LIBS veyra_core_objects ${CEF_STANDARD_LIBS} "-framework Cocoa" "-framework AudioToolbox"
    "-framework CoreAudio" "-framework Network" "-framework QuartzCore" "-framework Security"
    "-framework LocalAuthentication"  # Password re-authentication (features/passwords/os_auth_mac.mm).
    "-framework ScreenCaptureKit" "-framework ImageIO")  # Hover card pictures (platform/mac/thumbnail_mac.mm).

  add_executable(${CEF_TARGET} MACOSX_BUNDLE ${VEYRA_MAC_RESOURCES} main_mac.mm)
  SET_EXECUTABLE_TARGET_PROPERTIES(${CEF_TARGET})
  veyra_target_options(${CEF_TARGET})
  target_include_directories(${CEF_TARGET} PRIVATE "${CMAKE_SOURCE_DIR}" "${CEF_ROOT}" "${VEYRA_GENERATED_DIR}")
  target_link_libraries(${CEF_TARGET} ${VEYRA_MAC_LIBS})
  set_target_properties(${CEF_TARGET} PROPERTIES
    OUTPUT_NAME "Veyra"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/mac/Info.plist.in")

  COPY_MAC_FRAMEWORK("${CEF_TARGET}" "${CEF_BINARY_DIR}" "${CEF_APP}")

  # The updater helper (UPD-003, app/services/update/mac_install.h): a small
  # CEF-free program in Contents/MacOS that swaps in a staged Veyra.app after
  # Veyra quits, relaunches it and rolls back a version that does not start.
  add_executable(veyra_updater platform/mac/updater/veyra_updater_mac.cc)
  SET_EXECUTABLE_TARGET_PROPERTIES(veyra_updater)
  veyra_target_options(veyra_updater)
  target_include_directories(veyra_updater PRIVATE "${CMAKE_SOURCE_DIR}" "${VEYRA_GENERATED_DIR}")
  target_link_libraries(veyra_updater veyra_update_core)
  set_target_properties(veyra_updater PROPERTIES OUTPUT_NAME "veyra-updater")
  add_dependencies(${CEF_TARGET} veyra_updater)
  add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:veyra_updater>" "${CEF_APP}/Contents/MacOS/veyra-updater"
    COMMENT "Copying the updater helper"
    VERBATIM)

  # Browser-only VPN engine (docs/bridge/vpn_engine.md) in Contents/MacOS, signed with the bundle
  # (tools/release/mac_sign.sh). The test peer (test builds only) stays outside the bundle.
  set(_vpn_copy COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VEYRA_VPN_ENGINE_BIN}" "${CEF_APP}/Contents/MacOS/veyra-vpn")
  if(VEYRA_VPN_TESTPEER_BIN)
    list(APPEND _vpn_copy COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VEYRA_VPN_TESTPEER_BIN}" "${CEF_TARGET_OUT_DIR}/veyra-vpn-testpeer")
  endif()
  add_custom_target(veyra_vpn_copy ALL ${_vpn_copy} COMMENT "Copying the VPN engine" VERBATIM)
  add_dependencies(veyra_vpn_copy veyra_vpn_engine_build ${CEF_TARGET})

  foreach(_suffix_list ${CEF_HELPER_APP_SUFFIXES})
    string(REPLACE ":" ";" _suffix_list ${_suffix_list})
    list(GET _suffix_list 0 _name_suffix)
    list(GET _suffix_list 1 _target_suffix)
    list(GET _suffix_list 2 _plist_suffix)

    set(_helper_target "${CEF_HELPER_TARGET}${_target_suffix}")
    set(_helper_output_name "${CEF_HELPER_OUTPUT_NAME}${_name_suffix}")

    set(_helper_info_plist "${CMAKE_CURRENT_BINARY_DIR}/helper-Info${_target_suffix}.plist")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mac/helper-Info.plist.in" _plist_contents)
    string(REPLACE "\${EXECUTABLE_NAME}" "${_helper_output_name}" _plist_contents ${_plist_contents})
    string(REPLACE "\${PRODUCT_NAME}" "${_helper_output_name}" _plist_contents ${_plist_contents})
    string(REPLACE "\${BUNDLE_ID_SUFFIX}" "${_plist_suffix}" _plist_contents ${_plist_contents})
    string(REPLACE "\${VERSION_SHORT}" "${VERSION_SHORT}" _plist_contents ${_plist_contents})
    file(WRITE ${_helper_info_plist} ${_plist_contents})

    # Helpers link the core so renderers get the UI bridge (VeyraApp).
    add_executable(${_helper_target} MACOSX_BUNDLE process_helper_mac.cc)
    SET_EXECUTABLE_TARGET_PROPERTIES(${_helper_target})
    veyra_target_options(${_helper_target})
    target_include_directories(${_helper_target} PRIVATE "${CMAKE_SOURCE_DIR}" "${CEF_ROOT}" "${VEYRA_GENERATED_DIR}")
    target_link_libraries(${_helper_target} ${VEYRA_MAC_LIBS})
    set_target_properties(${_helper_target} PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST ${_helper_info_plist}
      OUTPUT_NAME ${_helper_output_name})

    add_dependencies(${CEF_TARGET} "${_helper_target}")
    add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory
              "${CEF_TARGET_OUT_DIR}/${_helper_output_name}.app"
              "${CEF_APP}/Contents/Frameworks/${_helper_output_name}.app"
      VERBATIM)
  endforeach()

  COPY_MAC_RESOURCES("${VEYRA_MAC_RESOURCES}" "mac/" "${CEF_TARGET}" "${CMAKE_CURRENT_SOURCE_DIR}" "${CEF_APP}")

  # The UI bundle is copied on every build, not only when the app relinks (a POST_BUILD step alone left a stale
  # ui/ in Veyra.app after UI-only changes, 2026-12-09). The POST_BUILD copy below stays for the first build.
  add_custom_target(veyra_mac_ui ALL
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${CEF_APP}/Contents/Resources/ui"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${VEYRA_UI_DIST}" "${CEF_APP}/Contents/Resources/ui"
    COMMENT "Copying internal UI bundle (every build)"
    VERBATIM)
  add_dependencies(veyra_mac_ui ${CEF_TARGET})
  add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${CEF_APP}/Contents/Resources/ui"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${VEYRA_UI_DIST}" "${CEF_APP}/Contents/Resources/ui"
    COMMENT "Copying internal UI bundle"
    VERBATIM)
  # Shields filter-list snapshot (AppResourceDir() = Contents/Resources).
  add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${CEF_APP}/Contents/Resources/shields"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/resources/shields" "${CEF_APP}/Contents/Resources/shields"
    COMMENT "Copying Shields filter lists"
    VERBATIM)
  # SES-010: Crashpad reads crash_reporter.cfg from Contents/Resources.
  if(VEYRA_CRASH_REPORTS)
    add_custom_command(TARGET ${CEF_TARGET} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/resources/crash_reporter.cfg" "${CEF_APP}/Contents/Resources/crash_reporter.cfg"
      COMMENT "Copying crash_reporter.cfg"
      VERBATIM)
  endif()
endif()
