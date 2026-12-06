foreach(name model window reflection interaction)
  lume_add_test(lume-dock-${name}-test dock_${name}_test.cpp
    LIBS lume-dock-runtime ole32 TIMEOUT 60
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
endforeach()
lume_add_test(lume-dock-snapshot-cache-test dock_snapshot_cache_test.cpp
  LIBS lume-dock-runtime ole32 TIMEOUT 25
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
set_tests_properties(lume-dock-snapshot-cache-test PROPERTIES LABELS "isolated;dock")
lume_add_test(lume-window-layer-policy-test window_layer_policy_test.cpp
  LIBS user32 gdi32 shell32 dwmapi comctl32 TIMEOUT 20
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
set_tests_properties(lume-window-layer-policy-test PROPERTIES LABELS "isolated;window-policy")
lume_add_test(lume-dock-context-menu-test dock_context_menu_test.cpp
  LIBS lume-dock-session ole32 TIMEOUT 30
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-dock-context-menu-test lume-material-dll LumeIconHost)
set_tests_properties(lume-dock-context-menu-test PROPERTIES LABELS "isolated;dock")
lume_add_test(lume-desktop-dock-settings-test desktop_dock_settings_test.cpp
  LIBS lume-desktop-application TIMEOUT 45
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-desktop-dock-settings-test lume-ui-assets lume-material-dll LumeIconHost)
set_tests_properties(lume-desktop-dock-settings-test PROPERTIES LABELS "isolated;dock")
add_test(NAME lume-launchpad-diagnostics-test COMMAND lume-dock-context-menu-test --drag-diagnostics)
set_tests_properties(lume-launchpad-diagnostics-test PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE LABELS "isolated;dock;diagnostics")
add_dependencies(lume-dock-window-test lume-material-dll)
add_dependencies(lume-dock-interaction-test lume-material-dll)
lume_add_test(lume-dock-application-layer-test dock_application_layer_test.cpp
  LIBS lume-dock-runtime ole32 TIMEOUT 30
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-dock-application-layer-test lume-material-dll)
lume_add_test(lume-launchpad-collection-test launchpad_collection_test.cpp
  LIBS lume-dock-runtime ole32 TIMEOUT 45
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-launchpad-collection-test lume-material-dll)
lume_add_test(lume-frame-clock-test frame_clock_test.cpp
  LIBS lume-dock-runtime dwmapi TIMEOUT 15
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_executable(lume-dock-preview EXCLUDE_FROM_ALL dock_preview.cpp)
target_compile_definitions(lume-dock-preview PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-preview PRIVATE lume-dock-runtime ole32 dwmapi)
set_target_properties(lume-dock-preview PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lume_enable_native_warnings(lume-dock-preview)
add_dependencies(lume-dock-preview lume-material-dll LumeIconHost)
add_executable(lume-dock-taskbar-probe EXCLUDE_FROM_ALL dock_taskbar_probe.cpp)
target_compile_definitions(lume-dock-taskbar-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-dock-taskbar-probe PRIVATE lume-dock-session ole32 comctl32)
set_target_properties(lume-dock-taskbar-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lume_enable_native_warnings(lume-dock-taskbar-probe)
add_executable(lume-dock-stacking-probe EXCLUDE_FROM_ALL dock_stacking_probe.cpp)
target_compile_definitions(lume-dock-stacking-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-stacking-probe PRIVATE lume-dock-runtime lume-widget-window ole32 dwmapi)
set_target_properties(lume-dock-stacking-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(lume-dock-stacking-probe lume-material-dll LumeIconHost)
add_executable(lume-dock-layer-recovery-probe EXCLUDE_FROM_ALL dock_layer_recovery_probe.cpp)
target_compile_definitions(lume-dock-layer-recovery-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-layer-recovery-probe PRIVATE lume-dock-runtime ole32)
set_target_properties(lume-dock-layer-recovery-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(lume-dock-layer-recovery-probe lume-material-dll)

add_executable(lume-dock-spectrum-probe EXCLUDE_FROM_ALL dock_spectrum_probe.cpp)
target_compile_definitions(lume-dock-spectrum-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-spectrum-probe PRIVATE lume-dock-runtime lume-widget-window ole32 dwmapi)
set_target_properties(lume-dock-spectrum-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(lume-dock-spectrum-probe lume-material-dll LumeIconHost)
add_executable(lume-launchpad-open-probe EXCLUDE_FROM_ALL launchpad_open_probe.cpp)
target_compile_definitions(lume-launchpad-open-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-launchpad-open-probe PRIVATE lume-dock-runtime lume-organizer-view lume-spectrum-view lume-widget-window ole32 dwmapi d3d11 dxgi)
set_target_properties(lume-launchpad-open-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_compile_options(lume-launchpad-open-probe PRIVATE /utf-8)
add_dependencies(lume-launchpad-open-probe lume-material-dll LumeIconHost)

add_executable(lume-dock-launchpad-lifecycle-probe EXCLUDE_FROM_ALL dock_launchpad_lifecycle_probe.cpp)
target_compile_definitions(lume-dock-launchpad-lifecycle-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-launchpad-lifecycle-probe PRIVATE lume-dock-runtime ole32 dwmapi psapi bcrypt comctl32)
set_target_properties(lume-dock-launchpad-lifecycle-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lume_enable_native_warnings(lume-dock-launchpad-lifecycle-probe)
add_dependencies(lume-dock-launchpad-lifecycle-probe lume-material-dll)
