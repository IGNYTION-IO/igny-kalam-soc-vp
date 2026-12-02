# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Test targets for the KSB pin adapter.
# =============================================================================
cmake_minimum_required(VERSION 3.24)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(KalamKSBPinsTests LANGUAGES CXX)
  include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/KalamVerilator.cmake")
  add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../../ip" ip)
  enable_testing()
endif()
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT TARGET kalam_ksb_pins)
  add_subdirectory("${_root}/adapters/ksb_pins" ksb-adapter)
endif()
file(READ "${_root}/spec/generated/manifest.json" _manifest)
string(JSON _label GET "${_manifest}" label)
string(JSON _hash GET "${_manifest}" config_sha256)
add_executable(kalam_ksb_test main.cpp)
target_compile_features(kalam_ksb_test PRIVATE cxx_std_17)
target_compile_options(kalam_ksb_test PRIVATE -Wall -Wextra -Werror)
target_include_directories(kalam_ksb_test PRIVATE "${_root}/adapters/ksb_pins/include")
target_include_directories(kalam_ksb_test PRIVATE "${_root}/adapters/include")
target_link_libraries(kalam_ksb_test PRIVATE kalam_ksb_pins kalam_ip_gpio kalam_regs_generated)
target_compile_definitions(kalam_ksb_test PRIVATE KALAM_CONFIG_LABEL="${_label}" KALAM_CONFIG_HASH="${_hash}"
  KALAM_EXPECTED_SDK="${KALAM_SYSTEMC_PREFIX_REAL}")
set_target_properties(kalam_ksb_test PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
foreach(_case write both reset hold halt partial unaligned changed peek_mismatch peek_refused peek_throw control_mismatch unpublished phase)
  add_test(NAME rtl_ksb_${_case} COMMAND kalam_ksb_test ${_case})
endforeach()
kalam_add_rtl_wrapper(kalam_ksb_master "${CMAKE_CURRENT_LIST_DIR}/master.json")
add_executable(kalam_ksb_rtl rtl.cpp)
target_compile_options(kalam_ksb_rtl PRIVATE -Wall -Wextra -Werror)
target_include_directories(kalam_ksb_rtl PRIVATE "${_root}/adapters/ksb_pins/include")
target_link_libraries(kalam_ksb_rtl PRIVATE kalam_ksb_pins kalam_ksb_master kalam_ip_gpio kalam_ip_counters kalam_regs_generated)
target_compile_definitions(kalam_ksb_rtl PRIVATE KALAM_CONFIG_LABEL="${_label}" KALAM_CONFIG_HASH="${_hash}")
set_target_properties(kalam_ksb_rtl PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
foreach(_case gpio_lt gpio_lt_reverse gpio_ut gpio_ut_reverse counter_lt counter_lt_reverse counter_ut counter_ut_reverse)
  add_test(NAME rtl_ksb_${_case} COMMAND kalam_ksb_rtl ${_case})
endforeach()
foreach(_consumer kalam_ksb_test kalam_ksb_rtl)
  if(_consumer STREQUAL "kalam_ksb_test")
    set(_source "${CMAKE_CURRENT_LIST_DIR}/main.cpp")
  else()
    set(_source "${CMAKE_CURRENT_LIST_DIR}/rtl.cpp")
  endif()
  add_custom_target(${_consumer}_headers
    COMMAND "${KALAM_PYTHON}" -B "${_root}/adapters/verilator/audit_headers.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --verilator-root "${VERILATOR_ROOT}" --source "${_source}"
      --output "${CMAKE_CURRENT_BINARY_DIR}/${_consumer}-header-audit.json" VERBATIM)
  add_dependencies(${_consumer} ${_consumer}_headers)
endforeach()
