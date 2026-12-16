# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-03
# Description : Build and lint targets for Verilated CPU blocks.
# =============================================================================
add_library(kalam_rtl_core_blocks INTERFACE)
target_include_directories(kalam_rtl_core_blocks INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/../adapters/verilator/include" "${CMAKE_CURRENT_SOURCE_DIR}/../cpu/include")
set(_kalam_rtl_package "${CMAKE_CURRENT_SOURCE_DIR}/pkg/rv32i_pkg.sv")
set(_kalam_rtl_waivers "${CMAKE_CURRENT_BINARY_DIR}/core_block_lint.vlt")

# The common package defines constants used by other blocks. Warnings in the
# block and in any student-provided sources remain fatal.
file(CONFIGURE OUTPUT "${_kalam_rtl_waivers}" CONTENT [=[
`verilator_config
lint_off -rule UNUSEDPARAM -file "@_kalam_rtl_package@"
]=] @ONLY)

set(_kalam_default_alu
  "${CMAKE_CURRENT_SOURCE_DIR}/core/alu.sv"
  "${CMAKE_CURRENT_SOURCE_DIR}/core/alu_adder.sv"
  "${CMAKE_CURRENT_SOURCE_DIR}/core/alu_shifter.sv"
  "${CMAKE_CURRENT_SOURCE_DIR}/core/alu_logic.sv"
  "${CMAKE_CURRENT_SOURCE_DIR}/core/alu_slt.sv")
foreach(_block alu_adder br_cmp imm_gen)
  set(_kalam_default_${_block} "${CMAKE_CURRENT_SOURCE_DIR}/core/${_block}.sv")
endforeach()

foreach(_block alu_adder br_cmp alu imm_gen)
  set(KALAM_RTL_SRC_${_block} "${_kalam_default_${_block}}"
    CACHE STRING "Ordered SystemVerilog sources for ${_block}; empty omits the block")
  if(NOT "${KALAM_RTL_SRC_${_block}}" STREQUAL "")
    kalam_add_combinational_rtl(kalam_rtl_${_block} "${_block}"
      "${_kalam_rtl_waivers}" "${_kalam_rtl_package}" ${KALAM_RTL_SRC_${_block}})
    string(TOUPPER "${_block}" _block_upper)
    target_compile_definitions(kalam_rtl_${_block} INTERFACE "KALAM_HAS_RTL_${_block_upper}=1")
    target_link_libraries(kalam_rtl_core_blocks INTERFACE kalam_rtl_${_block})
  endif()
endforeach()

foreach(_block pc_unit regfile)
  set(KALAM_RTL_SRC_${_block} "${CMAKE_CURRENT_SOURCE_DIR}/core/${_block}.sv"
    CACHE STRING "Ordered SystemVerilog sources for ${_block}; empty omits the block")
  if(NOT "${KALAM_RTL_SRC_${_block}}" STREQUAL "")
    set(_target kalam_rtl_${_block})
    add_library(${_target} STATIC)
    target_compile_features(${_target} PUBLIC cxx_std_17)
    target_include_directories(${_target} SYSTEM PUBLIC
      "${VERILATOR_ROOT}/include" "${VERILATOR_ROOT}/include/vltstd")
    kalam_verilate_core_block(${_target} "${_block}"
      "${_kalam_rtl_waivers}" "${_kalam_rtl_package}" "--x-initial;unique" ${KALAM_RTL_SRC_${_block}})

    add_executable(${_target}_test
      "${CMAKE_CURRENT_SOURCE_DIR}/../tests/rtl/core_blocks/${_block}.cpp")
    target_link_libraries(${_target}_test PRIVATE ${_target})
    target_compile_options(${_target}_test PRIVATE -Wall -Wextra -Werror)
    add_test(NAME rtl_${_block} COMMAND ${_target}_test)
    set_tests_properties(rtl_${_block} PROPERTIES LABELS rtl-core-blocks)
  endif()
endforeach()

if(TARGET kalam_rtl_alu_adder AND TARGET kalam_rtl_br_cmp)
  add_executable(kalam_rtl_core_blocks_test
    "${CMAKE_CURRENT_SOURCE_DIR}/../tests/rtl/core_blocks/main.cpp")
  target_link_libraries(kalam_rtl_core_blocks_test PRIVATE kalam_rtl_core_blocks)
  target_compile_options(kalam_rtl_core_blocks_test PRIVATE -Wall -Wextra -Werror)
  add_test(NAME rtl_core_blocks COMMAND kalam_rtl_core_blocks_test)
  set_tests_properties(rtl_core_blocks PROPERTIES LABELS rtl-core-blocks)
endif()

if(TARGET kalam_rtl_alu OR TARGET kalam_rtl_imm_gen)
  add_executable(kalam_rtl_alu_imm_test
    "${CMAKE_CURRENT_SOURCE_DIR}/../tests/rtl/core_blocks/alu_imm.cpp")
  target_link_libraries(kalam_rtl_alu_imm_test PRIVATE kalam_rtl_core_blocks)
  target_compile_options(kalam_rtl_alu_imm_test PRIVATE -Wall -Wextra -Werror)
  add_test(NAME rtl_alu_imm COMMAND kalam_rtl_alu_imm_test)
  set_tests_properties(rtl_alu_imm PROPERTIES LABELS rtl-core-blocks)
endif()

foreach(_block decoder lsu)
  set(KALAM_RTL_SRC_${_block} "${CMAKE_CURRENT_SOURCE_DIR}/core/${_block}.sv"
    CACHE STRING "Ordered SystemVerilog sources for ${_block}; empty omits the block")
  if(NOT "${KALAM_RTL_SRC_${_block}}" STREQUAL "")
    set(_target kalam_rtl_${_block})
    add_library(${_target} STATIC)
    target_compile_features(${_target} PUBLIC cxx_std_17)
    target_include_directories(${_target} SYSTEM PUBLIC
      "${VERILATOR_ROOT}/include" "${VERILATOR_ROOT}/include/vltstd")
    kalam_verilate_core_block(${_target} "${_block}"
      "${_kalam_rtl_waivers}" "${_kalam_rtl_package}" "" ${KALAM_RTL_SRC_${_block}})

    add_executable(${_target}_test
      "${CMAKE_CURRENT_SOURCE_DIR}/../tests/rtl/core_blocks/${_block}.cpp")
    target_link_libraries(${_target}_test PRIVATE ${_target})
    target_compile_options(${_target}_test PRIVATE -Wall -Wextra -Werror)
    add_test(NAME rtl_${_block} COMMAND ${_target}_test)
    set_tests_properties(rtl_${_block} PROPERTIES LABELS rtl-core-blocks)
  endif()
endforeach()
