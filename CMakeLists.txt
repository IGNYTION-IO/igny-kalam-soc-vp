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
  foreach(_rung ut lt)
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
