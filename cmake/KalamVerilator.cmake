# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : KalamVerilator.cmake
# Created     : 2026-11-27
# Description : Managed Verilator front end on the pinned SystemC kernel.
# =============================================================================
# The RTL frontend uses the managed SystemC and CCI kernel.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/KalamSystemC.cmake")
set(_kalam_verilator_root "$ENV{HOME}/Crucible/tools/verilator/5.052/verilator/share/verilator")
set(_kalam_verilator_shim "$ENV{HOME}/Crucible/tools/verilator/5.052/tool_bin/verilator")
set(KALAM_VERILATOR "${_kalam_verilator_shim}" CACHE FILEPATH "Managed Verilator 5.052 shim")
kalam_require_same_path("${KALAM_VERILATOR}" "${_kalam_verilator_shim}" "managed Verilator")
foreach(_setting VERILATOR_ROOT verilator_DIR)
  if(DEFINED ${_setting})
    kalam_require_same_path("${${_setting}}" "${_kalam_verilator_root}" "${_setting}")
  endif()
endforeach()
if(DEFINED ENV{VERILATOR_ROOT})
  kalam_require_same_path("$ENV{VERILATOR_ROOT}" "${_kalam_verilator_root}" "VERILATOR_ROOT environment")
endif()
if(DEFINED VERILATOR_BIN)
  kalam_require_same_path("${VERILATOR_BIN}" "${_kalam_verilator_shim}" "Verilator executable")
endif()
execute_process(COMMAND "${KALAM_VERILATOR}" --version RESULT_VARIABLE _result OUTPUT_VARIABLE _version)
if(NOT _result EQUAL 0 OR NOT _version MATCHES "^Verilator 5[.]052 ")
  message(FATAL_ERROR "KALAM_PIN_REFUSED: Verilator must identify as 5.052")
endif()
kalam_require_same_path("${CMAKE_MAKE_PROGRAM}"
  "$ENV{HOME}/Crucible/tools/make/4.4.1/tool_bin/make" "managed Make")
execute_process(COMMAND "${CMAKE_MAKE_PROGRAM}" --version RESULT_VARIABLE _result OUTPUT_VARIABLE _version)
if(NOT _result EQUAL 0 OR NOT _version MATCHES "^GNU Make 4[.]4[.]1\n")
  message(FATAL_ERROR "KALAM_PIN_REFUSED: Make must identify as 4.4.1")
endif()
set(VERILATOR_ROOT "${_kalam_verilator_root}" CACHE PATH "Pinned Verilator SDK" FORCE)
set(verilator_DIR "${_kalam_verilator_root}" CACHE PATH "Pinned Verilator package" FORCE)
set(VERILATOR_BIN "${_kalam_verilator_shim}" CACHE FILEPATH "Pinned managed frontend" FORCE)
cmake_policy(SET CMP0144 NEW)
find_package(verilator 5.052 EXACT CONFIG REQUIRED NO_DEFAULT_PATH PATHS "${_kalam_verilator_root}")
kalam_require_same_path("${VERILATOR_BIN}" "${_kalam_verilator_shim}" "Verilator executable after discovery")
set(_KALAM_RTL_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

# Each wrapper is a standalone Verilated module boundary. In-core SV module
# substitution requires the supplied structural interfaces; it is a later layer.
function(kalam_add_rtl_wrapper target description)
  kalam_require_same_path("${KALAM_PYTHON}"
    "$ENV{HOME}/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
    "managed Python interpreter")
  get_filename_component(_description "${description}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  set(_out "${CMAKE_CURRENT_BINARY_DIR}/${target}-generated")
  set(_generator "${_KALAM_RTL_ROOT}/adapters/verilator/generate.py")
  execute_process(COMMAND "${KALAM_PYTHON}" -B "${_generator}"
    --description "${_description}" --output-dir "${_out}" --verilator "${KALAM_VERILATOR}"
    RESULT_VARIABLE _result OUTPUT_VARIABLE _stdout ERROR_VARIABLE _stderr)
  if(NOT _result EQUAL 0)
    message(FATAL_ERROR "RTL_WRAPPER_GENERATION_REFUSED: ${_stdout}${_stderr}")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_description}" "${_generator}")
  file(READ "${_out}/manifest.json" _manifest)
  add_library(${target} STATIC "${_out}/main.cpp")
  target_compile_features(${target} PUBLIC cxx_std_17)
  target_link_libraries(${target} PUBLIC SystemC::cci ${CMAKE_DL_LIBS})
  target_include_directories(${target} PUBLIC "${_out}"
    "${_KALAM_RTL_ROOT}/adapters/verilator/include" "${_KALAM_RTL_ROOT}/adapters/include")
  target_compile_definitions(${target} PUBLIC KALAM_EXPECTED_SDK="${KALAM_SYSTEMC_PREFIX_REAL}")
  target_include_directories(${target} SYSTEM PUBLIC "${VERILATOR_ROOT}/include" "${VERILATOR_ROOT}/include/vltstd")
  set_source_files_properties("${_out}/main.cpp" PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
  # The upstream package otherwise discovers a host ccache on its own.
  set(OBJCACHE_ENABLED OFF)
  foreach(_view model student)
    string(JSON _available GET "${_manifest}" views ${_view} available)
    string(JSON _count LENGTH "${_manifest}" views ${_view} sources)
    math(EXPR _last "${_count} - 1")
    set(_sources)
    foreach(_i RANGE ${_last})
      string(JSON _source GET "${_manifest}" views ${_view} sources ${_i})
      list(APPEND _sources "${_source}")
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_source}")
    endforeach()
    if(_available)
      string(JSON _module GET "${_manifest}" views ${_view} module)
      string(JSON _prefix GET "${_manifest}" views ${_view} prefix)
      verilate(${target} SYSTEMC SOURCES ${_sources} TOP_MODULE "${_module}" PREFIX "${_prefix}"
        THREADS 1 VERILATOR_ARGS -Wall --pins-sc-uint --x-assign 0 --x-initial 0 --no-x-initial-edge)
    endif()
  endforeach()
  # Audit the actual compile command of the generated wrapper, including its
  # native Verilator headers before compiling any consumer.
  add_custom_target(${target}_headers
    COMMAND "${KALAM_PYTHON}" -B "${_KALAM_RTL_ROOT}/adapters/verilator/audit_headers.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --verilator-root "${VERILATOR_ROOT}"
      --source "${_out}/main.cpp" VERBATIM)
  add_dependencies(${target} ${target}_headers)
endfunction()

# Native core blocks use explicit port evaluation without a simulation kernel.
function(kalam_verilate_core_block target block waivers package flags)
  set(_sources)
  foreach(_source IN LISTS ARGN)
    cmake_path(ABSOLUTE_PATH _source BASE_DIRECTORY "${CMAKE_SOURCE_DIR}" NORMALIZE)
    list(APPEND _sources "${_source}")
  endforeach()
  set(_flags -Wall --no-timing ${flags})
  set(OBJCACHE_ENABLED OFF)
  verilate(${target} TOP_MODULE "${block}" PREFIX "V_kalam_${block}" THREADS 1
    SOURCES "${waivers}" "${package}" ${_sources} VERILATOR_ARGS ${_flags})
  add_custom_target(${target}_lint
    COMMAND "${KALAM_VERILATOR}" --lint-only ${_flags} --top-module "${block}"
      "${waivers}" "${package}" ${_sources}
    VERBATIM)
endfunction()

function(kalam_add_combinational_rtl target block waivers package)
  set(_adapter "${_KALAM_RTL_ROOT}/adapters/verilator/${block}.cpp")
  add_library(${target} STATIC "${_adapter}")
  target_compile_features(${target} PUBLIC cxx_std_17)
  target_include_directories(${target} PUBLIC
    "${_KALAM_RTL_ROOT}/adapters/verilator/include" "${_KALAM_RTL_ROOT}/cpu/include")
  target_include_directories(${target} SYSTEM PRIVATE
    "${VERILATOR_ROOT}/include" "${VERILATOR_ROOT}/include/vltstd")
  set_source_files_properties("${_adapter}" PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
  kalam_verilate_core_block(${target} "${block}" "${waivers}" "${package}" "" ${ARGN})
endfunction()
