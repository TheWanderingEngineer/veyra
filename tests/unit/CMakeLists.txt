# Unit tests: every tests/unit/*_test.cc, plus the CEF-free code they cover
# (alloy_menu, bookmarks_bar, find_in_page, url_input, internal_pages, link_open_rules, error_pages, page_basics, page_canvas, private_browsing, profile_files, tabs/tab_strip_model, tabs/tab_sleep, tabs/tab_audio, tabs/nav_history, window_layout, services/db and every app/features/*/core/).
file(GLOB VEYRA_UNIT_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*_test.cc")
file(GLOB_RECURSE VEYRA_UNIT_TESTED_SRCS CONFIGURE_DEPENDS
  "${CMAKE_SOURCE_DIR}/app/services/*.cc"
  "${CMAKE_SOURCE_DIR}/app/features/*/core/*.cc")
# The sync collection adapters' CEF-free part (app/features/sync/collections/core).
file(GLOB VEYRA_SYNC_COLLECTIONS_SRCS CONFIGURE_DEPENDS
  "${CMAKE_SOURCE_DIR}/app/features/sync/collections/core/*.cc")
list(APPEND VEYRA_UNIT_TESTED_SRCS ${VEYRA_SYNC_COLLECTIONS_SRCS})
list(REMOVE_DUPLICATES VEYRA_UNIT_TESTED_SRCS)
set(VEYRA_UNIT_TEST_SRCS
  main.cc
  ${VEYRA_UNIT_TESTS}
  ${VEYRA_UNIT_TESTED_SRCS}
  ${CMAKE_SOURCE_DIR}/app/core/alloy_menu.cc
  ${CMAKE_SOURCE_DIR}/app/core/bookmarks_bar.cc
  ${CMAKE_SOURCE_DIR}/app/core/error_pages.cc
  ${CMAKE_SOURCE_DIR}/app/core/find_in_page.cc
  ${CMAKE_SOURCE_DIR}/app/core/internal_pages.cc
  ${CMAKE_SOURCE_DIR}/app/core/link_open_rules.cc
  ${CMAKE_SOURCE_DIR}/app/core/page_basics.cc
  ${CMAKE_SOURCE_DIR}/app/core/page_canvas.cc
  ${CMAKE_SOURCE_DIR}/app/core/private_browsing.cc
  ${CMAKE_SOURCE_DIR}/app/core/profile_files.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/tab_audio.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/nav_history.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/tab_sleep.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/tab_preview.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/split_pairs.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/tab_strip_model.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/tab_undo.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/ghost_tabs.cc
  ${CMAKE_SOURCE_DIR}/app/core/tabs/smart_title.cc
  ${CMAKE_SOURCE_DIR}/app/core/url_input.cc
  ${CMAKE_SOURCE_DIR}/app/core/window_layout.cc
  )

add_executable(veyra_unit_tests ${VEYRA_UNIT_TEST_SRCS})
SET_EXECUTABLE_TARGET_PROPERTIES(veyra_unit_tests)
veyra_target_options(veyra_unit_tests)
target_include_directories(veyra_unit_tests PRIVATE "${CMAKE_SOURCE_DIR}" "${CEF_ROOT}" "${VEYRA_GENERATED_DIR}")
target_link_libraries(veyra_unit_tests cef_gtest veyra_sqlite veyra_sodium veyra_zstd veyra_update_deps veyra_shields_rust)
add_dependencies(veyra_unit_tests veyra_shields_rust_build)
# Shields tests load the bundled filter lists from the source tree.
target_compile_definitions(veyra_unit_tests PRIVATE
  "VEYRA_SHIELDS_RESOURCES=\"${CMAKE_SOURCE_DIR}/resources/shields\""
  # Sync protocol test vectors of the Go reference (tests/unit/sync_protocol_crypto_test.cc).
  "VEYRA_SYNC_VECTORS=\"${CMAKE_SOURCE_DIR}/server/veyra-sync/synccrypto/testdata/vectors.json\""
  # Veyra Vault test vectors of the Go reference (tests/unit/vault_crypto_test.cc; skipped while absent).
  "VEYRA_VAULT_VECTORS=\"${CMAKE_SOURCE_DIR}/server/veyra-sync/vaultcrypto/testdata/vectors.json\""
  # Google's genuine CRLSet / PKI Metadata component files (tests/unit/certdata_test.cc).
  "VEYRA_CERTDATA_FIXTURES=\"${CMAKE_SOURCE_DIR}/tests/fixtures/certdata\"")
if(OS_WINDOWS)
  # Console test runner (CEF's defaults target the GUI subsystem).
  set_target_properties(veyra_unit_tests PROPERTIES WIN32_EXECUTABLE FALSE)
  # Win32-only, CEF-free: which page popups a tab's close waits for.
  target_sources(veyra_unit_tests PRIVATE "${CMAKE_SOURCE_DIR}/app/platform/win/tab_close_guard_win.cc")
endif()
if(OS_MAC)
  # The audio device outputs (app/services/audio/coreaudio_output_mac.cc) are
  # compiled in with every features/*/core/ file; the tests use null outputs.
  target_link_libraries(veyra_unit_tests "-framework AudioToolbox" "-framework CoreAudio")
  # The OS keystore (Keychain; app/services/crypto/keystore_mac.mm): Objective-C++ file, so not in
  # the *.cc glob above.
  target_sources(veyra_unit_tests PRIVATE "${CMAKE_SOURCE_DIR}/app/services/crypto/keystore_mac.mm")
  # keystore_mac.mm reads VEYRA_TEST_HOOKS (its test keystore) from the generated build config.
  target_include_directories(veyra_unit_tests PRIVATE "${VEYRA_GENERATED_DIR}")
  target_link_libraries(veyra_unit_tests "-framework CoreFoundation" "-framework Security")
endif()

add_test(NAME veyra_unit_tests COMMAND veyra_unit_tests)

# Shields engine benchmark (SHLD-008; results in docs/adr/0005). Not a test:
# run out/<preset>/tests/unit/veyra_shields_bench.exe by hand.
file(GLOB VEYRA_SHIELDS_SERVICE_SRCS CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/app/services/shields/*.cc")
add_executable(veyra_shields_bench "${CMAKE_SOURCE_DIR}/tests/perf/shields_bench.cc" ${VEYRA_SHIELDS_SERVICE_SRCS})
SET_EXECUTABLE_TARGET_PROPERTIES(veyra_shields_bench)
veyra_target_options(veyra_shields_bench)
target_include_directories(veyra_shields_bench PRIVATE "${CMAKE_SOURCE_DIR}")
target_link_libraries(veyra_shields_bench veyra_shields_rust veyra_zstd)
add_dependencies(veyra_shields_bench veyra_shields_rust_build)
target_compile_definitions(veyra_shields_bench PRIVATE
  "VEYRA_SHIELDS_RESOURCES=\"${CMAKE_SOURCE_DIR}/resources/shields\""
  # Sync protocol test vectors of the Go reference (tests/unit/sync_protocol_crypto_test.cc).
  "VEYRA_SYNC_VECTORS=\"${CMAKE_SOURCE_DIR}/server/veyra-sync/synccrypto/testdata/vectors.json\"")
if(OS_WINDOWS)
  target_link_libraries(veyra_shields_bench psapi)  # working-set numbers
  set_target_properties(veyra_shields_bench PROPERTIES WIN32_EXECUTABLE FALSE)
endif()

# UI sound renderer and meter (tools/sounds/README.md). Not a test: run
# out/<preset>/tools_sounds/veyra_sfx_render.exe <folder> by hand.
add_subdirectory("${CMAKE_SOURCE_DIR}/tools/sounds" "${CMAKE_BINARY_DIR}/tools_sounds")
