# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-14
# Description : Build for the IP tests, standalone or from the root build.
# =============================================================================
# IP tests. Standalone: configure this directory with CMake 4.4.5 as igny installs it; it selects
# the SystemC/CCI SDK through cmake/KalamSystemC.cmake and builds ip/ from source.
cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(KalamIPTests LANGUAGES CXX)
  include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/KalamSystemC.cmake")
  add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../ip" ip)
  if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../devices/CMakeLists.txt")
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../devices" devices)
  endif()
  enable_testing()
endif()
if(NOT DEFINED KALAM_PYTHON OR NOT EXISTS "${KALAM_PYTHON}")
  message(FATAL_ERROR "Select the managed Python interpreter with -DKALAM_PYTHON=...")
endif()
kalam_require_same_path("${KALAM_PYTHON}"
  "$ENV{HOME}/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
  "managed Python interpreter")
get_filename_component(KALAM_VP_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

# The configuration identity a platform would pass to every view, read from a generated manifest
# (agreement A7). Sets <prefix>_LABEL, <prefix>_SHA256, <prefix>_VARIANT (0 or 1), <prefix>_REGMAP.
function(kalam_manifest_identity manifest prefix)
  if(NOT EXISTS "${manifest}")
    message(FATAL_ERROR "generated manifest not found: ${manifest}")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
  file(READ "${manifest}" json)
  string(JSON label GET "${json}" label)
  string(JSON sha GET "${json}" config_sha256)
  string(JSON variant GET "${json}" variant)
  string(JSON regmap GET "${json}" regmap_sha256)
  if(variant)
    set(variant 1)
  else()
    set(variant 0)
  endif()
  set(${prefix}_LABEL "${label}" PARENT_SCOPE)
  set(${prefix}_SHA256 "${sha}" PARENT_SCOPE)
  set(${prefix}_VARIANT "${variant}" PARENT_SCOPE)
  set(${prefix}_REGMAP "${regmap}" PARENT_SCOPE)
endfunction()
kalam_manifest_identity("${KALAM_VP_ROOT}/spec/generated/manifest.json" KALAM_DEFAULT)

# A test executable. IDENTITY names a kalam_manifest_identity prefix (default: KALAM_DEFAULT).
function(kalam_ip_test name)
  cmake_parse_arguments(T "" "IDENTITY" "SOURCES;LIBS" ${ARGN})
  if(NOT T_IDENTITY)
    set(T_IDENTITY KALAM_DEFAULT)
  endif()
  add_executable(${name} ${T_SOURCES})
  target_link_libraries(${name} PRIVATE ${T_LIBS})
  target_compile_definitions(${name} PRIVATE
    KALAM_TEST_CONFIG_LABEL="${${T_IDENTITY}_LABEL}"
    KALAM_TEST_CONFIG_SHA256="${${T_IDENTITY}_SHA256}"
    KALAM_TEST_CONFIG_VARIANT=${${T_IDENTITY}_VARIANT}
    KALAM_TEST_DEFAULT_REGMAP_SHA256="${KALAM_DEFAULT_REGMAP}")
  kalam_ip_flags(${name})
  set_target_properties(${name} PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
  add_test(NAME ${name} COMMAND ${name})
endfunction()

kalam_ip_test(ip_bus_helper_test SOURCES common/bus_test.cpp LIBS kalam_ip_view)
kalam_ip_test(ip_answer_check_test SOURCES common/answer_check_test.cpp LIBS kalam_ip_engine)
add_subdirectory(gpio)
add_subdirectory(counters)
add_subdirectory(memory)
add_subdirectory(ksb_decoder)
add_subdirectory(simctl)
add_subdirectory(spim)
add_subdirectory(i2cm)
add_subdirectory(i2cs)
add_subdirectory(spis)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../devices/CMakeLists.txt")
  add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../devices" device-tests)
endif()

add_test(NAME ip_view_guard
  COMMAND "${KALAM_PYTHON}" -I -B "${CMAKE_CURRENT_LIST_DIR}/check_views.py" "${KALAM_VP_ROOT}")
