# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-14
# Description : Build for the CCI readiness probe.
# =============================================================================
cmake_minimum_required(VERSION 3.24)
project(KalamCCIReadiness LANGUAGES CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/KalamSystemC.cmake")
if(NOT DEFINED KALAM_PYTHON OR NOT EXISTS "${KALAM_PYTHON}")
  message(FATAL_ERROR "Select the igny foundation Python with -DKALAM_PYTHON=...")
endif()
kalam_require_same_path("${KALAM_PYTHON}"
  "$ENV{HOME}/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
  "managed Python interpreter")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_executable(kalam_g1 main.cpp)
set_target_properties(kalam_g1 PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO
  BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
target_compile_options(kalam_g1 PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(kalam_g1 PRIVATE KALAM_EXPECTED_SDK="${KALAM_SYSTEMC_PREFIX_REAL}")
target_link_libraries(kalam_g1 PRIVATE SystemC::cci ${CMAKE_DL_LIBS})
add_custom_target(kalam_g1_headers
  COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_LIST_DIR}/audit_headers.py"
    --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
  VERBATIM)
add_dependencies(kalam_g1 kalam_g1_headers)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/pinning.txt" CONTENT
  "sdk=${KALAM_SYSTEMC_PREFIX_REAL}\ninclude=${KALAM_SYSTEMC_PREFIX_REAL}/include\nsystemc=$<TARGET_FILE:SystemC::systemc>\ncci=$<TARGET_FILE:SystemC::cci>\ncmake=${CMAKE_COMMAND}\ncompiler=${CMAKE_CXX_COMPILER}\nmake=${CMAKE_MAKE_PROGRAM}\n")
enable_testing()
add_test(NAME cci_preset COMMAND kalam_g1)
