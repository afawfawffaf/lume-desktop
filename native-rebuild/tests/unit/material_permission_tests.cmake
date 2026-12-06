lume_add_test(lume-material-capture-permission-test material_capture_permission_test.cpp
  TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-material-capture-permission-test PROPERTIES LABELS "isolated;material")

lume_add_test(lume-material-capture-permission-session-test material_capture_permission_session_test.cpp
  LIBS lume-material-permission-session user32 TIMEOUT 10
  OUTPUT_DIR "${CMAKE_BINARY_DIR}")
set_tests_properties(lume-material-capture-permission-session-test PROPERTIES LABELS "isolated;material")
