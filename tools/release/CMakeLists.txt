# veyra_release_tool: keygen / package / manifest / verify / make-installer
# (UPD-002, UPD-007, UPD-009; docs/RELEASE.md). Portable C++ (Windows now,
# macOS later), no CEF. Built next to veyra.exe in out/<preset>/app/<config>.

add_executable(veyra_release_tool release_tool.cc)
SET_EXECUTABLE_TARGET_PROPERTIES(veyra_release_tool)
veyra_target_options(veyra_release_tool)
target_include_directories(veyra_release_tool PRIVATE "${CMAKE_SOURCE_DIR}" "${VEYRA_GENERATED_DIR}")
target_link_libraries(veyra_release_tool veyra_update_core)
if(OS_WINDOWS)
  target_link_libraries(veyra_release_tool bcrypt delayimp)
  set_target_properties(veyra_release_tool PROPERTIES WIN32_EXECUTABLE FALSE)
endif()
set_target_properties(veyra_release_tool PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app/$<CONFIG>")
