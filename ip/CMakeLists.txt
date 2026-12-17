# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-14
# Description : Build for the Kalam-SoC IP models and the shared engine.
# =============================================================================
# Kalam-SoC IP models (SystemC/CCI). Included by a parent project that has already selected the
# SystemC/CCI SDK through cmake/KalamSystemC.cmake, so SystemC::cci exists here.
if(NOT TARGET SystemC::cci)
  message(FATAL_ERROR "ip/: include cmake/KalamSystemC.cmake before adding this directory")
endif()
get_filename_component(KALAM_SPEC_DIR "${CMAKE_CURRENT_LIST_DIR}/../spec" ABSOLUTE)

function(kalam_ip_flags target)
  set_target_properties(${target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO POSITION_INDEPENDENT_CODE YES)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Werror)
endfunction()

# The register bank consumer API (spec/include). Generated descriptors are a separate target, so a
# view target that does not link it cannot include a generated header (contract C3 guard).
add_library(kalam_regs_api INTERFACE)
target_include_directories(kalam_regs_api INTERFACE "${KALAM_SPEC_DIR}/include")
add_library(kalam_regs_generated INTERFACE)
target_include_directories(kalam_regs_generated INTERFACE "${KALAM_SPEC_DIR}/generated/include")
target_link_libraries(kalam_regs_generated INTERFACE kalam_regs_api)

add_subdirectory(common)
add_subdirectory(gpio)
add_subdirectory(counters)
add_subdirectory(memory)
add_subdirectory(ksb_decoder)
add_subdirectory(simctl)
add_subdirectory(spim)
add_subdirectory(i2cm)
add_subdirectory(i2cs)
add_subdirectory(spis)
