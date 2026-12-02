# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Test targets for the Verilator wrappers.
# =============================================================================
# Supports standalone and root-project builds.
cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(KalamRTLWrapperTests LANGUAGES CXX)
  enable_testing()
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/KalamVerilator.cmake")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT DEFINED KALAM_PROBE_DESCRIPTION)
  set(KALAM_PROBE_DESCRIPTION "${CMAKE_CURRENT_LIST_DIR}/probe.json")
endif()
kalam_add_rtl_wrapper(kalam_rtl_probe "${KALAM_PROBE_DESCRIPTION}")
add_executable(kalam_rtl_test main.cpp)
target_link_libraries(kalam_rtl_test PRIVATE kalam_rtl_probe)
target_compile_options(kalam_rtl_test PRIVATE -Wall -Wextra -Werror)
set_target_properties(kalam_rtl_test PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
add_test(NAME rtl_wrapper_generator COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_LIST_DIR}/test_generator.py")
foreach(_case default student mixed reversed unknown typo model_only late_view wrong_expected)
  add_test(NAME rtl_wrapper_${_case} COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_LIST_DIR}/expect.py"
    --binary "$<TARGET_FILE:kalam_rtl_test>" --case ${_case})
endforeach()
set_tests_properties(rtl_wrapper_generator PROPERTIES TIMEOUT 30)
if(TARGET kalam_ip_gpio AND TARGET kalam_ip_counters)
  add_subdirectory(pins)
endif()
