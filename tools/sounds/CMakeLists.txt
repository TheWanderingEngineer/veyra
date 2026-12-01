# veyra_sfx_render (tools/sounds/README.md): renders every UI sound pack and
# event to WAV files and measures them. CEF-free, built with the unit tests
# (tests/unit/CMakeLists.txt adds this folder); never part of the app.
add_executable(veyra_sfx_render
  sfx_render.cc
  sfx_measure.h
  "${CMAKE_SOURCE_DIR}/app/features/sounds/core/sfx_model.cc"
  "${CMAKE_SOURCE_DIR}/app/features/sounds/core/sfx_synth.cc"
  "${CMAKE_SOURCE_DIR}/app/features/ambient/core/dsp.cc")
SET_EXECUTABLE_TARGET_PROPERTIES(veyra_sfx_render)
veyra_target_options(veyra_sfx_render)
target_include_directories(veyra_sfx_render PRIVATE "${CMAKE_SOURCE_DIR}")
if(OS_WINDOWS)
  set_target_properties(veyra_sfx_render PROPERTIES WIN32_EXECUTABLE FALSE)
endif()
