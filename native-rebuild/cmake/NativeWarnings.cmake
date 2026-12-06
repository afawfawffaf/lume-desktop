function(lume_enable_native_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /utf-8)
  elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
  lume_enable_pch(${target})
endfunction()

# Precompiled headers for the shared heavy includes. nlohmann/json.hpp is
# 929KB and was parsed by 130+ translation units; windows.h is the other
# dominant cost on MSVC. Precompiling these per target keeps the parse to one
# PCH build per target instead of one per source file. Core targets that must
# stay platform-independent only precompile the standard headers.
# Hooked from lume_enable_native_warnings so every target that opts into the
# warning policy also opts into the PCH policy; LUME_PCH=OFF disables it.
option(LUME_PCH "Precompile heavy shared headers" ON)
function(lume_enable_pch target)
  if(NOT LUME_PCH OR NOT MSVC OR NOT TARGET ${target})
    return()
  endif()
  if(CMAKE_VERSION VERSION_LESS 3.16)
    return()
  endif()
  get_target_property(_lume_pch_type ${target} TYPE)
  if(_lume_pch_type STREQUAL "INTERFACE_LIBRARY")
    return()
  endif()
  get_target_property(_lume_pch_sources ${target} SOURCES)
  if(NOT _lume_pch_sources)
    return()
  endif()
  # Skip C-only or RC-only targets; the PCH list below is C++-only.
  get_target_property(_lume_pch_langs ${target} LINKER_LANGUAGE)
  # json.hpp is quoted relative to the repo root; targets whose include dirs
  # do not contain the root (core/taskbar, platform/windows/taskbar) cannot
  # resolve it, so only enable it when the path resolves.
  set(_lume_json_header "${CMAKE_CURRENT_SOURCE_DIR}/vendor/nlohmann/json.hpp")
  if(EXISTS "${_lume_json_header}")
    target_precompile_headers(${target} PRIVATE
      <string>
      <vector>
      <map>
      <memory>
      <functional>
      "vendor/nlohmann/json.hpp"
    )
  else()
    target_precompile_headers(${target} PRIVATE
      <string>
      <vector>
      <map>
      <memory>
      <functional>
    )
  endif()
  if(target STREQUAL "lume-core" OR target STREQUAL "lume-mpv-stream")
    # Platform-independent targets: no windows.h in the PCH.
    return()
  endif()
  # Tests stay out of the windows.h PCH: windows.h defines macro identifiers
  # (small, near, far, min, max) that 23 test files use as plain identifiers,
  # and injecting the header into every TU would rename-test them all. The
  # json.hpp PCH below still covers the dominant parse cost.
  if(target MATCHES "-test$" OR target MATCHES "probe$" OR target MATCHES "fixture$")
    return()
  endif()
  # windows.h now reaches every TU of this target through the PCH, even when
  # the source never included it. Some targets do not define NOMINMAX (their
  # sources were written expecting windows.h macros only where they included
  # windows.h themselves). Force the macro so std::min/std::max keep working
  # everywhere; defining it again where targets already do is harmless.
  target_compile_definitions(${target} PRIVATE NOMINMAX)
  target_precompile_headers(${target} PRIVATE <windows.h>)
endfunction()

# Register a unit test with the standard Lume boilerplate: repo include dir,
# UNICODE definitions, native warnings (+PCH via the warning hook), ctest
# registration with an optional TIMEOUT, RUN_SERIAL and OUTPUT_DIR.
#   lume_add_test(lume-foo-test foo_test.cpp LIBS lume-core TIMEOUT 15
#     RUN_SERIAL OUTPUT_DIR "${CMAKE_BINARY_DIR}")
# Sources are positional: they follow the name and run up to the LIBS
# keyword; everything after LIBS must be keywords (LIBS list, TIMEOUT n,
# RUN_SERIAL flag, OUTPUT_DIR path). OUTPUT_DIR is only passed for targets
# that previously set RUNTIME_OUTPUT_DIRECTORY explicitly; without it the
# exe stays in the current binary directory (tests/unit), matching the
# pre-refactor layout.
# Policy widens over some old handwritten blocks: every target gets
# _WIN32_WINNT/WINVER (previously only ~half did) and, under MINGW, -static
# (previously only a subset). Both widenings are inert on MSVC / direction-
# consistent with the packaging contract; see the conversion notes.
function(lume_add_test name)
  cmake_parse_arguments(LUME_TEST "RUN_SERIAL" "TIMEOUT;OUTPUT_DIR" "LIBS" ${ARGN})
  if(LUME_TEST_KEYWORDS_MISSING_VALUES)
    message(FATAL_ERROR "lume_add_test(${name}): keyword without value: ${LUME_TEST_KEYWORDS_MISSING_VALUES}")
  endif()
  add_executable(${name} ${LUME_TEST_UNPARSED_ARGUMENTS})
  target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_definitions(${name} PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  if(LUME_TEST_OUTPUT_DIR)
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${LUME_TEST_OUTPUT_DIR}")
  endif()
  if(MINGW)
    target_link_options(${name} PRIVATE -static)
  endif()
  target_link_libraries(${name} PRIVATE ${LUME_TEST_LIBS})
  lume_enable_native_warnings(${name})
  add_test(NAME ${name} COMMAND ${name})
  if(LUME_TEST_TIMEOUT)
    set_tests_properties(${name} PROPERTIES TIMEOUT ${LUME_TEST_TIMEOUT})
  endif()
  if(LUME_TEST_RUN_SERIAL)
    set_tests_properties(${name} PROPERTIES RUN_SERIAL TRUE)
  endif()
endfunction()
