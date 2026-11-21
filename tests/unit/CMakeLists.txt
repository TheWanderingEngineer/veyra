set(VEYRA_UNIT_TEST_SRCS
  main.cc
  url_input_test.cc
  ${CMAKE_SOURCE_DIR}/app/core/url_input.cc
  )

add_executable(veyra_unit_tests ${VEYRA_UNIT_TEST_SRCS})
SET_EXECUTABLE_TARGET_PROPERTIES(veyra_unit_tests)
target_include_directories(veyra_unit_tests PRIVATE "${CMAKE_SOURCE_DIR}" "${CEF_ROOT}")
target_link_libraries(veyra_unit_tests cef_gtest)
if(OS_WINDOWS)
  # Console test runner (CEF's defaults target the GUI subsystem).
  set_target_properties(veyra_unit_tests PROPERTIES WIN32_EXECUTABLE FALSE)
endif()

add_test(NAME veyra_unit_tests COMMAND veyra_unit_tests)
