# Unit tests: every tests/unit/*_test.cc, plus the CEF-free code they cover
# (url_input, internal_pages, error_pages, private_browsing, services/db and every app/features/*/core/).
file(GLOB VEYRA_UNIT_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*_test.cc")
file(GLOB_RECURSE VEYRA_UNIT_TESTED_SRCS CONFIGURE_DEPENDS
  "${CMAKE_SOURCE_DIR}/app/services/*.cc"
  "${CMAKE_SOURCE_DIR}/app/features/*/core/*.cc")
set(VEYRA_UNIT_TEST_SRCS
  main.cc
  ${VEYRA_UNIT_TESTS}
  ${VEYRA_UNIT_TESTED_SRCS}
  ${CMAKE_SOURCE_DIR}/app/core/error_pages.cc
  ${CMAKE_SOURCE_DIR}/app/core/internal_pages.cc
  ${CMAKE_SOURCE_DIR}/app/core/private_browsing.cc
  ${CMAKE_SOURCE_DIR}/app/core/url_input.cc
  )

add_executable(veyra_unit_tests ${VEYRA_UNIT_TEST_SRCS})
SET_EXECUTABLE_TARGET_PROPERTIES(veyra_unit_tests)
target_include_directories(veyra_unit_tests PRIVATE "${CMAKE_SOURCE_DIR}" "${CEF_ROOT}")
target_link_libraries(veyra_unit_tests cef_gtest veyra_sqlite)
if(OS_WINDOWS)
  # Console test runner (CEF's defaults target the GUI subsystem).
  set_target_properties(veyra_unit_tests PROPERTIES WIN32_EXECUTABLE FALSE)
endif()

add_test(NAME veyra_unit_tests COMMAND veyra_unit_tests)
