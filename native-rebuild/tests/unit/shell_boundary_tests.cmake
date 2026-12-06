lume_add_test(lume-island-media-adapter-test island_media_adapter_test.cpp
  LIBS lume-island-media-adapter TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-island-media-adapter-test PROPERTIES LABELS "isolated;music;dynamic-island")

lume_add_test(lume-diagnostic-job-session-test diagnostic_job_session_test.cpp
  LIBS lume-diagnostic-job-session TIMEOUT 20
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-diagnostic-job-session-test PROPERTIES LABELS "isolated;diagnostics")

lume_add_test(lume-desktop-service-lifecycle-test desktop_service_lifecycle_test.cpp
  LIBS lume-desktop-service-lifecycle TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-desktop-service-lifecycle-test PROPERTIES LABELS "isolated;shell")

lume_add_test(lume-music-library-coordinator-test music_library_coordinator_test.cpp
  LIBS lume-music-library-coordinator TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-music-library-coordinator-test PROPERTIES LABELS "isolated;music")

lume_add_test(lume-notes-material-selection-test notes_material_selection_test.cpp ${PROJECT_SOURCE_DIR}/apps/shell/notes_session.cpp
  LIBS lume-core lume-platform-windows user32 TIMEOUT 15
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-notes-material-selection-test PROPERTIES LABELS "isolated;material;notes")

lume_add_test(lume-music-material-menu-test music_material_menu_test.cpp
  LIBS lume-music-desktop-controls ole32 user32 TIMEOUT 20
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
set_tests_properties(lume-music-material-menu-test PROPERTIES LABELS "isolated;material;music")

lume_add_test(lume-desktop-island-notifications-test desktop_island_notifications_test.cpp
  LIBS lume-desktop-application TIMEOUT 45
  OUTPUT_DIR "${CMAKE_BINARY_DIR}" RUN_SERIAL)
add_dependencies(lume-desktop-island-notifications-test lume-ui-assets)
set_tests_properties(lume-desktop-island-notifications-test PROPERTIES LABELS "isolated;dynamic-island;notifications")
