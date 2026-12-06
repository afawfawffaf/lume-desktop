lume_add_test(lume-external-lyrics-test external_lyrics_test.cpp ../../core/dynamic_island/island_model.cpp
  LIBS lume-core lume-music-accounts TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-external-lyrics-test PROPERTIES LABELS "isolated;dynamic-island")

lume_add_test(lume-island-notification-preferences-test island_notification_preferences_test.cpp ../../apps/shell/island_notification_preferences.cpp
  TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-island-notification-preferences-test PROPERTIES LABELS "isolated;dynamic-island")
lume_add_test(lume-island-reminder-scheduler-test island_reminder_scheduler_test.cpp ../../apps/shell/island_reminder_scheduler.cpp
  TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-island-reminder-scheduler-test PROPERTIES LABELS "isolated;dynamic-island")
lume_add_test(lume-island-notification-receiver-test island_notification_receiver_test.cpp ../../platform/windows/dynamic_island/notification_receiver.cpp ../../platform/windows/diagnostics/runtime_log.cpp
  LIBS runtimeobject user32 ole32 oleaut32 dbghelp TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-island-notification-receiver-test PROPERTIES LABELS "isolated;dynamic-island")
# 手写：add_test COMMAND 带 wav 资产路径参数，lume_add_test 不支持带参 COMMAND
add_executable(lume-island-notification-audio-test island_notification_audio_test.cpp)
target_include_directories(lume-island-notification-audio-test PRIVATE ../..)
target_compile_features(lume-island-notification-audio-test PRIVATE cxx_std_17)
set_target_properties(lume-island-notification-audio-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(lume-island-notification-audio-test lume-ui-assets)
lume_enable_native_warnings(lume-island-notification-audio-test)
add_test(NAME lume-island-notification-audio-test COMMAND lume-island-notification-audio-test
  "${CMAKE_BINARY_DIR}/ui/assets/notifications/off-work-squidward.wav")
set_tests_properties(lume-island-notification-audio-test PROPERTIES TIMEOUT 10 LABELS "isolated;dynamic-island")

lume_add_test(lume-island-notification-session-test island_notification_session_test.cpp
  LIBS lume-dynamic-island ole32 gdiplus TIMEOUT 15
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
set_tests_properties(lume-island-notification-session-test PROPERTIES LABELS "isolated;dynamic-island")
lume_add_test(lume-island-shape-mask-test island_shape_mask_test.cpp
  TIMEOUT 30
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-island-shape-mask-test PROPERTIES LABELS "isolated;dynamic-island")

lume_add_test(lume-island-animation-updates-test island_animation_updates_test.cpp
  LIBS lume-dynamic-island ole32 gdiplus TIMEOUT 60
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-island-animation-updates-test lume-ui-assets)
set_tests_properties(lume-island-animation-updates-test PROPERTIES LABELS "isolated;dynamic-island")
lume_add_test(lume-island-content-motion-test island_content_motion_test.cpp
  LIBS lume-dynamic-island ole32 gdiplus TIMEOUT 20
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
set_tests_properties(lume-island-content-motion-test PROPERTIES LABELS "isolated;dynamic-island")

lume_add_test(lume-dynamic-island-test dynamic_island_test.cpp
  LIBS lume-dynamic-island ole32 gdiplus TIMEOUT 90
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-dynamic-island-test lume-ui-assets)
set_tests_properties(lume-dynamic-island-test PROPERTIES LABELS "isolated;dynamic-island")
lume_add_test(lume-island-almanac-test island_almanac_test.cpp
  LIBS lume-dynamic-island gdiplus ole32 TIMEOUT 30
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-island-almanac-test PROPERTIES LABELS "isolated;dynamic-island")
add_test(NAME lume-island-shelf-controls-test COMMAND lume-dynamic-island-test --shelf-controls-only)
set_tests_properties(lume-island-shelf-controls-test PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE LABELS "isolated;dynamic-island")
add_test(NAME lume-island-browser-overlay-test COMMAND lume-dynamic-island-test --browser-overlay-only)
set_tests_properties(lume-island-browser-overlay-test PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE LABELS "isolated;dynamic-island")
lume_add_test(lume-dynamic-island-glass-test dynamic_island_glass_test.cpp
  LIBS lume-dynamic-island ole32 TIMEOUT 30
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-dynamic-island-glass-test lume-material-dll)
set_tests_properties(lume-dynamic-island-glass-test PROPERTIES LABELS "isolated;dynamic-island")
lume_add_test(lume-desktop-dynamic-island-test desktop_dynamic_island_test.cpp
  LIBS lume-desktop-application TIMEOUT 45
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-desktop-dynamic-island-test lume-ui-assets)
set_tests_properties(lume-desktop-dynamic-island-test PROPERTIES LABELS "dynamic-island")
lume_add_test(lume-webview-island-release-test webview_island_release_test.cpp
  LIBS lume-page-window lume-core ole32 user32 TIMEOUT 35
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-webview-island-release-test lume-ui-assets)
set_tests_properties(lume-webview-island-release-test PROPERTIES WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-webview-island-release-test PROPERTIES LABELS "webview2;interactive;dynamic-island")
add_executable(lume-island-expand-probe EXCLUDE_FROM_ALL island_expand_probe.cpp)
target_compile_definitions(lume-island-expand-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-island-expand-probe PRIVATE lume-dynamic-island ole32 dwmapi d3d11 dxgi)
set_target_properties(lume-island-expand-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(lume-island-expand-probe lume-material-dll)

add_executable(lume-island-glass-interaction-probe EXCLUDE_FROM_ALL island_glass_interaction_probe.cpp)
target_compile_definitions(lume-island-glass-interaction-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-island-glass-interaction-probe PRIVATE lume-dynamic-island ole32 gdiplus)
set_target_properties(lume-island-glass-interaction-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lume_enable_native_warnings(lume-island-glass-interaction-probe)
add_dependencies(lume-island-glass-interaction-probe lume-material-dll)

add_executable(lume-dock-island-interaction-probe EXCLUDE_FROM_ALL dock_island_interaction_probe.cpp)
target_compile_definitions(lume-dock-island-interaction-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-island-interaction-probe PRIVATE lume-dynamic-island lume-dock-runtime ole32 dwmapi gdiplus)
set_target_properties(lume-dock-island-interaction-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
lume_enable_native_warnings(lume-dock-island-interaction-probe)
add_dependencies(lume-dock-island-interaction-probe lume-material-dll)

add_executable(lume-island-preview-demo EXCLUDE_FROM_ALL island_preview_demo.cpp)
target_compile_definitions(lume-island-preview-demo PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-island-preview-demo PRIVATE lume-dynamic-island ole32)
set_target_properties(lume-island-preview-demo PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(lume-island-preview-demo lume-ui-assets)
lume_enable_native_warnings(lume-island-preview-demo)
add_executable(lume-island-interaction-probe EXCLUDE_FROM_ALL island_interaction_probe.cpp)
target_compile_definitions(lume-island-interaction-probe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-island-interaction-probe PRIVATE lume-dynamic-island ole32 gdiplus)
set_target_properties(lume-island-interaction-probe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(lume-island-interaction-probe lume-ui-assets)
lume_enable_native_warnings(lume-island-interaction-probe)

# 剪贴板列表的滚动规则（滚轮与点击滚动条共用）。
lume_add_test(lume-shelf-scroll-test shelf_scroll_test.cpp
  TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-shelf-scroll-test PROPERTIES LABELS "isolated;dynamic-island")

# 拖出：指针拖动阈值与 CF_HDROP 打包。
lume_add_test(lume-island-drag-source-test island_drag_source_test.cpp ../../platform/windows/dynamic_island/island_drag_source.cpp ../../platform/windows/dynamic_island/island_drop_target.cpp
  LIBS user32 shell32 ole32 TIMEOUT 20
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-island-drag-source-test PROPERTIES LABELS "isolated;dynamic-island")

lume_add_test(lume-island-drop-target-test island_drop_target_test.cpp ../../platform/windows/dynamic_island/island_drag_source.cpp
  LIBS user32 shell32 ole32 TIMEOUT 20
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-island-drop-target-test PROPERTIES LABELS "isolated;dynamic-island")
