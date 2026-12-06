foreach(name model render image editor)
  lume_add_test(lume-screenshot-${name}-test screenshot_${name}_test.cpp
    LIBS lume-screenshot TIMEOUT 45
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
endforeach()
foreach(name menu shortcut window session page_protocol context_menu annular_region)
  lume_add_test(lume-radial-${name}-test radial_${name}_test.cpp
    LIBS lume-radial-session ole32 TIMEOUT 30
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
endforeach()
add_dependencies(lume-radial-window-test lume-material-dll)
add_dependencies(lume-radial-session-test lume-material-dll)
add_executable(lume-radial-preview EXCLUDE_FROM_ALL radial_preview.cpp)
target_compile_definitions(lume-radial-preview PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-radial-preview PRIVATE lume-radial-runtime ole32 dwmapi)
set_target_properties(lume-radial-preview PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lume_enable_native_warnings(lume-radial-preview)
add_dependencies(lume-radial-preview lume-material-dll)
