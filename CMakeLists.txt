# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-14
# Description : Root build: SDK admission, libraries, firmware and test targets.
# =============================================================================
cmake_minimum_required(VERSION 3.24)
# The managed Make, as igny installs it, unless one is given (CMake would otherwise find gmake first).
if(NOT DEFINED CMAKE_MAKE_PROGRAM AND CMAKE_GENERATOR STREQUAL "Unix Makefiles")
  set(CMAKE_MAKE_PROGRAM "$ENV{HOME}/Crucible/tools/make/4.4.1/tool_bin/make" CACHE FILEPATH "Make as igny installs it")
endif()
project(KalamSoC LANGUAGES CXX)
# Optimise unless the user chose a build type; the user's own CMAKE_CXX_FLAGS come later and win.
# CMake's optimised build types would also switch assertions off (NDEBUG), so none of them is the default.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  string(PREPEND CMAKE_CXX_FLAGS "-O1 ")
endif()
include(cmake/KalamSystemC.cmake)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/KalamVerilator.cmake")
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/KalamVerilator.cmake")
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(KALAM_PYTHON "$ENV{HOME}/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
    CACHE FILEPATH "The igny foundation Python")
kalam_require_same_path("${KALAM_PYTHON}"
  "$ENV{HOME}/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
  "managed Python interpreter")
enable_testing()

# Each IP and device directory carries its own build file.
foreach(_dir ip devices)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/CMakeLists.txt")
    add_subdirectory(${_dir})
  endif()
endforeach()
add_library(kalam_iss STATIC cpu/iss.cpp)
target_include_directories(kalam_iss PUBLIC cpu/include)
target_compile_options(kalam_iss PRIVATE -Wall -Wextra -Werror)
add_library(kalam_cpu_views INTERFACE)
target_link_libraries(kalam_cpu_views INTERFACE kalam_iss SystemC::cci ${CMAKE_DL_LIBS})
target_include_directories(kalam_cpu_views INTERFACE adapters/include ip/common/include spec/include)
target_compile_definitions(kalam_cpu_views INTERFACE KALAM_EXPECTED_SDK="${KALAM_SYSTEMC_PREFIX_REAL}")
add_library(kalam_platform INTERFACE)
target_link_libraries(kalam_platform INTERFACE kalam_cpu_views)
target_include_directories(kalam_platform INTERFACE platform/include)
if(TARGET kalam_ip_gpio AND TARGET kalam_ip_counters)
  add_library(kalam_platform_ip INTERFACE)
  target_link_libraries(kalam_platform_ip INTERFACE kalam_platform kalam_ip_gpio kalam_ip_counters kalam_regs_generated)
  if(TARGET kalam_ip_memory)
    add_library(kalam_platform_memory INTERFACE)
    target_link_libraries(kalam_platform_memory INTERFACE kalam_platform_ip kalam_ip_memory)
    if(TARGET kalam_ip_ksb_decoder AND TARGET kalam_ip_simctl)
      add_library(kalam_platform_decoder INTERFACE)
      target_link_libraries(kalam_platform_decoder INTERFACE kalam_platform_memory kalam_ip_ksb_decoder kalam_ip_simctl)
    endif()
  endif()
endif()

# The runner can opt into the delivered debugger binding when present.
if(TARGET kalam_platform_decoder
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/debug/rsp/CMakeLists.txt"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/debug/kalam/CMakeLists.txt")
  add_subdirectory(debug/rsp)
  add_subdirectory(debug/kalam)
  add_library(kalam_platform_debug_session STATIC platform/debug_session.cpp)
  target_link_libraries(kalam_platform_debug_session PUBLIC kalam_platform_decoder PRIVATE kalam_debug_binding)
  target_link_libraries(kalam_platform_debug_session PUBLIC riscv_rsp)
  target_compile_options(kalam_platform_debug_session PRIVATE -Wall -Wextra -Werror)
endif()

# Optional producer builds consume the platform targets and own their implementations.
foreach(_dir models rtl adapters/verilator adapters/ksb_pins vp fw)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/CMakeLists.txt")
    add_subdirectory(${_dir})
  endif()
endforeach()

add_executable(kalam_wrapper_test tests/platform/main.cpp)
target_link_libraries(kalam_wrapper_test PRIVATE kalam_platform ${CMAKE_DL_LIBS})
target_compile_options(kalam_wrapper_test PRIVATE -Wall -Wextra -Werror)
set_target_properties(kalam_wrapper_test PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
add_custom_target(kalam_wrapper_headers
  COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/cmake/audit_consumer.py"
    --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
    --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/main.cpp"
  VERBATIM)
add_dependencies(kalam_wrapper_test kalam_wrapper_headers)
foreach(_case ut lt1 lt16 misaligned misaligned_lh misaligned_lhu fetch_error typed_error undefined response_error missing_response
    latency wait reset hold input1 input16 hole pause unwind clock zero_quantum rung typo budget
    raw_defaults_ut raw_defaults_lt delayed_controls)
  add_test(NAME wrapper_${_case} COMMAND kalam_wrapper_test ${_case})
  set_tests_properties(wrapper_${_case} PROPERTIES LABELS wrapper)
endforeach()
add_test(NAME platform_build_hooks
  COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/test_build_hooks.py")
set_tests_properties(platform_build_hooks PROPERTIES LABELS build-hooks)
add_test(NAME platform_ctest_inventory
  COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/test_ctest_inventory.py")
set_tests_properties(platform_ctest_inventory PROPERTIES LABELS build-hooks)
# Checks must not depend on host packages beyond the guide's prerequisites.
add_test(NAME host_paths
  COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/host/check_host_paths.py")
add_test(NAME host_paths_self_test
  COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/host/check_host_paths.py" --self-test)
set_tests_properties(host_paths host_paths_self_test PROPERTIES LABELS host-paths)
# The generated register files in spec/generated must be what spec/regmap.yaml and the generator give.
add_test(NAME spec_generated_current
  COMMAND "${KALAM_PYTHON}" -E -s -B "${CMAKE_CURRENT_SOURCE_DIR}/spec/generate.py" --check)
set_tests_properties(spec_generated_current PROPERTIES LABELS spec)
if(TARGET kalam_ip_gpio AND TARGET kalam_ip_counters)
  add_executable(kalam_ip_binding_test tests/platform/ip/main.cpp)
  target_link_libraries(kalam_ip_binding_test PRIVATE kalam_platform_ip)
  target_compile_options(kalam_ip_binding_test PRIVATE -Wall -Wextra -Werror)
  set_target_properties(kalam_ip_binding_test PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
  add_custom_target(kalam_ip_binding_headers
    COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/cmake/audit_consumer.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/ip/main.cpp"
    VERBATIM)
  add_dependencies(kalam_ip_binding_test kalam_ip_binding_headers)
  foreach(_case ut ut_erased lt1 lt16 ut_hold lt1_hold lt16_hold ut_reset lt16_reset ut_stop ut_stop_reset lt16_stop fault invalid_param lt_rearm)
    add_test(NAME platform_ip_${_case} COMMAND kalam_ip_binding_test ${_case})
    set_tests_properties(platform_ip_${_case} PROPERTIES LABELS platform-ip)
  endforeach()
endif()
if(TARGET kalam_platform_memory)
  add_executable(kalam_memory_test tests/platform/memory/main.cpp)
  target_link_libraries(kalam_memory_test PRIVATE kalam_platform_memory)
  target_compile_options(kalam_memory_test PRIVATE -Wall -Wextra -Werror)
  set_target_properties(kalam_memory_test PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
  add_custom_target(kalam_memory_headers
    COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/cmake/audit_consumer.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/memory/main.cpp"
    VERBATIM)
  add_dependencies(kalam_memory_test kalam_memory_headers)
  foreach(_case ut lt1 lt16 ut_hold lt16_hold ut_reset lt16_reset validation missing budget param_mismatch late_profile late_quantum short wrong_window typed status timed imem_mismatch late_clock)
    add_test(NAME platform_memory_${_case} COMMAND kalam_memory_test ${_case})
    set_tests_properties(platform_memory_${_case} PROPERTIES LABELS platform-memory)
  endforeach()
endif()
if(TARGET kalam_platform_decoder)
  add_executable(kalam_cpu_debug_test tests/cpu/debug/main.cpp)
  target_link_libraries(kalam_cpu_debug_test PRIVATE kalam_platform_decoder)
  target_compile_options(kalam_cpu_debug_test PRIVATE -Wall -Wextra -Werror)
  set_target_properties(kalam_cpu_debug_test PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
  add_custom_target(kalam_cpu_debug_headers
    COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/cmake/audit_consumer.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/cpu/debug/main.cpp"
    VERBATIM)
  add_dependencies(kalam_cpu_debug_test kalam_cpu_debug_headers)
  add_test(NAME cpu_debug COMMAND "${KALAM_PYTHON}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/cpu/run_debug_checks.py" --binary $<TARGET_FILE:kalam_cpu_debug_test>)
  set_tests_properties(cpu_debug PROPERTIES LABELS cpu-debug)

  add_executable(kalam_simctl_integration_test tests/platform/simctl/main.cpp)
  target_link_libraries(kalam_simctl_integration_test PRIVATE kalam_platform_decoder)
  target_compile_options(kalam_simctl_integration_test PRIVATE -Wall -Wextra -Werror)
  set_target_properties(kalam_simctl_integration_test PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
  add_custom_target(kalam_simctl_integration_headers
    COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/cmake/audit_consumer.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/simctl/main.cpp"
    VERBATIM)
  add_dependencies(kalam_simctl_integration_test kalam_simctl_integration_headers)
  foreach(_case ut lt1 lt16 ut_fail lt16_fail ut_alias lt16_alias ut_hold lt16_hold ut_reset lt16_reset ut_halt lt16_halt ut_budget lt16_budget host_timing host_final_drain lt_cancel)
    add_test(NAME platform_simctl_${_case} COMMAND kalam_simctl_integration_test ${_case})
    set_tests_properties(platform_simctl_${_case} PROPERTIES LABELS platform-simctl)
  endforeach()
  add_executable(kalam_decoder_test tests/platform/decoder/main.cpp)
  target_link_libraries(kalam_decoder_test PRIVATE kalam_platform_decoder)
  target_compile_options(kalam_decoder_test PRIVATE -Wall -Wextra -Werror)
  set_target_properties(kalam_decoder_test PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
  add_custom_target(kalam_decoder_headers
    COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/cmake/audit_consumer.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/decoder/main.cpp"
    VERBATIM)
  add_dependencies(kalam_decoder_test kalam_decoder_headers)
  foreach(_case ut lt1 lt16 ut_memory lt16_memory ut_hold lt16_hold ut_reset lt16_reset ut_unavailable lt16_unavailable)
    add_test(NAME platform_decoder_${_case} COMMAND kalam_decoder_test ${_case})
    set_tests_properties(platform_decoder_${_case} PROPERTIES LABELS platform-decoder)
  endforeach()
endif()
if(TARGET kalam_platform_debug_session)
  add_executable(kalam_debug_session_test tests/platform/debug_session/main.cpp)
  target_link_libraries(kalam_debug_session_test PRIVATE kalam_platform_debug_session)
  target_compile_options(kalam_debug_session_test PRIVATE -Wall -Wextra -Werror)
  add_custom_target(kalam_debug_session_headers
    COMMAND "${KALAM_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/cmake/audit_consumer.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --source "${CMAKE_CURRENT_SOURCE_DIR}/tests/platform/debug_session/main.cpp"
    VERBATIM)
  add_dependencies(kalam_debug_session_test kalam_debug_session_headers)
  foreach(_case ut lt budget failure quantum sink_failure kernel_failure)
    add_test(NAME platform_debug_session_${_case} COMMAND kalam_debug_session_test ${_case})
    set_tests_properties(platform_debug_session_${_case} PROPERTIES LABELS platform-debug-session)
  endforeach()
  # Expected complete control words from the packed B3 port contract.
  add_test(NAME cpu_pc_decode_lui COMMAND kalam_debug_session_test pc_decode ut 0x37 0x3418000)
  add_test(NAME cpu_pc_decode_auipc COMMAND kalam_debug_session_test pc_decode ut 0x17 0x2c18000)
  add_test(NAME cpu_pc_decode_jal COMMAND kalam_debug_session_test pc_decode ut 0x6f 0x2024008)
  add_test(NAME cpu_pc_decode_jalr COMMAND kalam_debug_session_test pc_decode ut 0x67 0x2404004)
  add_test(NAME cpu_pc_decode_fence COMMAND kalam_debug_session_test pc_decode ut 0xf 0x0)
  add_test(NAME cpu_pc_decode_ecall COMMAND kalam_debug_session_test pc_decode ut 0x73 0x1)
  add_test(NAME cpu_pc_decode_ebreak COMMAND kalam_debug_session_test pc_decode ut 0x100073 0x1)
  add_test(NAME cpu_pc_decode_branch0 COMMAND kalam_debug_session_test pc_decode ut 0x63 0x10080)
  add_test(NAME cpu_pc_decode_branch1 COMMAND kalam_debug_session_test pc_decode ut 0x1063 0x10090)
  add_test(NAME cpu_pc_decode_branch4 COMMAND kalam_debug_session_test pc_decode ut 0x4063 0x100c0)
  add_test(NAME cpu_pc_decode_branch5 COMMAND kalam_debug_session_test pc_decode ut 0x5063 0x100d0)
  add_test(NAME cpu_pc_decode_branch6 COMMAND kalam_debug_session_test pc_decode ut 0x6063 0x100e0)
  add_test(NAME cpu_pc_decode_branch7 COMMAND kalam_debug_session_test pc_decode ut 0x7063 0x100f0)
  add_test(NAME cpu_pc_decode_load0 COMMAND kalam_debug_session_test pc_decode ut 0x3 0x2403000)
  add_test(NAME cpu_pc_decode_load1 COMMAND kalam_debug_session_test pc_decode ut 0x1003 0x2403200)
  add_test(NAME cpu_pc_decode_load2 COMMAND kalam_debug_session_test pc_decode ut 0x2003 0x2403400)
  add_test(NAME cpu_pc_decode_load4 COMMAND kalam_debug_session_test pc_decode ut 0x4003 0x2403100)
  add_test(NAME cpu_pc_decode_load5 COMMAND kalam_debug_session_test pc_decode ut 0x5003 0x2403300)
  add_test(NAME cpu_pc_decode_store0 COMMAND kalam_debug_session_test pc_decode ut 0x23 0x408800)
  add_test(NAME cpu_pc_decode_store1 COMMAND kalam_debug_session_test pc_decode ut 0x1023 0x408a00)
  add_test(NAME cpu_pc_decode_store2 COMMAND kalam_debug_session_test pc_decode ut 0x2023 0x408c00)
  add_test(NAME cpu_pc_decode_opimm0 COMMAND kalam_debug_session_test pc_decode ut 0x13 0x2400000)
  add_test(NAME cpu_pc_decode_op0 COMMAND kalam_debug_session_test pc_decode ut 0x33 0x2000000)
  add_test(NAME cpu_pc_decode_opimm1 COMMAND kalam_debug_session_test pc_decode ut 0x1013 0x2480000)
  add_test(NAME cpu_pc_decode_op1 COMMAND kalam_debug_session_test pc_decode ut 0x1033 0x2080000)
  add_test(NAME cpu_pc_decode_opimm2 COMMAND kalam_debug_session_test pc_decode ut 0x2013 0x24c0000)
  add_test(NAME cpu_pc_decode_op2 COMMAND kalam_debug_session_test pc_decode ut 0x2033 0x20c0000)
  add_test(NAME cpu_pc_decode_opimm3 COMMAND kalam_debug_session_test pc_decode ut 0x3013 0x2500000)
  add_test(NAME cpu_pc_decode_op3 COMMAND kalam_debug_session_test pc_decode ut 0x3033 0x2100000)
  add_test(NAME cpu_pc_decode_opimm4 COMMAND kalam_debug_session_test pc_decode ut 0x4013 0x2540000)
  add_test(NAME cpu_pc_decode_op4 COMMAND kalam_debug_session_test pc_decode ut 0x4033 0x2140000)
  add_test(NAME cpu_pc_decode_opimm5 COMMAND kalam_debug_session_test pc_decode ut 0x5013 0x2580000)
  add_test(NAME cpu_pc_decode_op5 COMMAND kalam_debug_session_test pc_decode ut 0x5033 0x2180000)
  add_test(NAME cpu_pc_decode_opimm6 COMMAND kalam_debug_session_test pc_decode ut 0x6013 0x2600000)
  add_test(NAME cpu_pc_decode_op6 COMMAND kalam_debug_session_test pc_decode ut 0x6033 0x2200000)
  add_test(NAME cpu_pc_decode_opimm7 COMMAND kalam_debug_session_test pc_decode ut 0x7013 0x2640000)
  add_test(NAME cpu_pc_decode_op7 COMMAND kalam_debug_session_test pc_decode ut 0x7033 0x2240000)
  add_test(NAME cpu_pc_decode_sub COMMAND kalam_debug_session_test pc_decode ut 0x40000033 0x2040000)
  add_test(NAME cpu_pc_decode_sra COMMAND kalam_debug_session_test pc_decode ut 0x40005033 0x21c0000)
  add_test(NAME cpu_pc_decode_srai COMMAND kalam_debug_session_test pc_decode ut 0x40005013 0x25c0000)
  add_test(NAME cpu_pc_decode_illegal0 COMMAND kalam_debug_session_test pc_decode ut 0x0 0x2)
  add_test(NAME cpu_pc_decode_illegal1 COMMAND kalam_debug_session_test pc_decode ut 0xffffffff 0x2)
  add_test(NAME cpu_pc_decode_illegal2 COMMAND kalam_debug_session_test pc_decode ut 0x2063 0x2)
  add_test(NAME cpu_pc_decode_illegal3 COMMAND kalam_debug_session_test pc_decode ut 0x3063 0x2)
  add_test(NAME cpu_pc_decode_illegal4 COMMAND kalam_debug_session_test pc_decode ut 0x3067 0x2)
  add_test(NAME cpu_pc_decode_illegal5 COMMAND kalam_debug_session_test pc_decode ut 0x3003 0x2)
  add_test(NAME cpu_pc_decode_illegal6 COMMAND kalam_debug_session_test pc_decode ut 0x6003 0x2)
  add_test(NAME cpu_pc_decode_illegal7 COMMAND kalam_debug_session_test pc_decode ut 0x3023 0x2)
  add_test(NAME cpu_pc_decode_illegal8 COMMAND kalam_debug_session_test pc_decode ut 0x100f 0x2)
  add_test(NAME cpu_pc_decode_illegal9 COMMAND kalam_debug_session_test pc_decode ut 0x200073 0x2)
  add_test(NAME cpu_pc_decode_illegal10 COMMAND kalam_debug_session_test pc_decode ut 0x2001013 0x2)
  add_test(NAME cpu_pc_decode_illegal11 COMMAND kalam_debug_session_test pc_decode ut 0x2005013 0x2)
  add_test(NAME cpu_pc_decode_illegal12 COMMAND kalam_debug_session_test pc_decode ut 0x2000033 0x2)
  add_test(NAME cpu_pc_decode_illegal13 COMMAND kalam_debug_session_test pc_decode ut 0x40001033 0x2)
  foreach(_rung ut lt)
    add_test(NAME platform_pc_gate_${_rung} COMMAND kalam_debug_session_test pc_gate ${_rung})
    foreach(_scenario idle reset closing stop exit fail halt budget hold rearm raw_pc)
      add_test(NAME platform_pc_loop_${_rung}_${_scenario}
        COMMAND kalam_debug_session_test pc_loop ${_rung} ${_scenario})
    endforeach()
    foreach(_entry attach target)
      add_test(NAME platform_pc_late_${_rung}_${_entry}
        COMMAND kalam_debug_session_test pc_late ${_rung} ${_entry})
    endforeach()
    foreach(_case pc4 misaligned halted halt_pc auipc target reset pins order lock)
      add_test(NAME platform_pc_authority_${_rung}_${_case}
        COMMAND kalam_debug_session_test pc_authority ${_rung} ${_case})
    endforeach()
    foreach(_mode rtl shadow)
      foreach(_entry attach endpoint target)
        add_test(NAME platform_pc_refusal_${_rung}_${_mode}_${_entry}
          COMMAND kalam_debug_session_test pc_attachment ${_rung} ${_mode} ${_entry})
      endforeach()
    endforeach()
    foreach(_mode model rtl shadow)
      add_test(NAME platform_pc_session_${_rung}_${_mode}
        COMMAND kalam_debug_session_test pc_session ${_rung} ${_mode} none)
    endforeach()
    add_test(NAME platform_pc_fetch_raw_${_rung}
      COMMAND kalam_debug_session_test pc_session ${_rung} rtl raw_pc)
    foreach(_fault reset halt_reset pc4 misaligned closing halted halt_pc exit fail budget branch jalr_bit no_misaligned unconditional_branch stop missing access)
      add_test(NAME platform_pc_shadow_${_rung}_${_fault}
        COMMAND kalam_debug_session_test pc_session ${_rung} shadow ${_fault})
    endforeach()
    foreach(_mode model rtl shadow rtl_adder rtl_comparator shadow_adder shadow_comparator missing)
      set(_name platform_debug_session_blocks_${_rung}_${_mode})
      add_test(NAME ${_name} COMMAND kalam_debug_session_test ${_rung} ${_mode})
      set_tests_properties(${_name} PROPERTIES LABELS platform-debug-session)
    endforeach()
    foreach(_alu model rtl shadow)
      foreach(_adder model rtl shadow)
        add_test(NAME platform_debug_session_datapath_${_rung}_${_alu}_${_adder}
          COMMAND kalam_debug_session_test datapath ${_rung} ${_alu}_${_adder})
      endforeach()
    endforeach()
    foreach(_mode rtl shadow)
      foreach(_op add sub shift logic slt)
        add_test(NAME platform_debug_session_datapath_${_rung}_${_mode}_alu_${_op}
          COMMAND kalam_debug_session_test datapath ${_rung} ${_mode}_alu_${_op})
      endforeach()
      foreach(_type i s b u j)
        add_test(NAME platform_debug_session_datapath_${_rung}_${_mode}_imm_${_type}
          COMMAND kalam_debug_session_test datapath ${_rung} ${_mode}_imm_${_type})
      endforeach()
    endforeach()
    foreach(_case alu imm_gen model_imm_correct rtl_imm_correct shadow_imm_correct)
      add_test(NAME platform_debug_session_datapath_${_rung}_${_case}
        COMMAND kalam_debug_session_test datapath ${_rung} ${_case})
    endforeach()
    foreach(_cause ecall ebreak illegal misaligned_load misaligned_store misaligned_target attach endpoint target budget_edge)
      set(_name platform_debug_session_halt_${_rung}_${_cause})
      add_test(NAME ${_name} COMMAND kalam_debug_session_test halt ${_rung} ${_cause})
      set_tests_properties(${_name} PROPERTIES LABELS platform-debug-session)
    endforeach()
  endforeach()
endif()
foreach(_dir tests/ip tests/devices tests/rtl tests/vp tests/fw tests/debug tests/core_blocks)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/CMakeLists.txt")
    add_subdirectory(${_dir})
  endif()
endforeach()
