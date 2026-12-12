# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-02
# Description : The simulator that vp/kalam_vp.py runs.
# =============================================================================
# Built only when the platform session it runs on is part of the build.
if(TARGET kalam_platform_debug_session)
  add_executable(kalam-vp-sim main.cpp)
  target_link_libraries(kalam-vp-sim PRIVATE kalam_platform_debug_session kalam_dev_board)
  # The RTL views of the core blocks the build was configured with (KALAM_RTL_SRC_<block>).
  if(TARGET kalam_rtl_core_blocks)
    target_link_libraries(kalam-vp-sim PRIVATE kalam_rtl_core_blocks)
  endif()
  # The GDB server for kalam_vp.py run --gdb (KALAM_HAS_GDB_DRIVER), when the build has its driver.
  if(TARGET kalam_gdb_driver)
    target_link_libraries(kalam-vp-sim PRIVATE kalam_gdb_driver)
  endif()
  target_compile_options(kalam-vp-sim PRIVATE -Wall -Wextra -Werror)
  set_target_properties(kalam-vp-sim PROPERTIES BUILD_RPATH "${KALAM_SYSTEMC_PREFIX_REAL}/lib")
  # The SDK dependency audit runs on this program's real compile command, as for every consumer.
  add_custom_target(kalam_vp_sim_headers
    COMMAND "${KALAM_PYTHON}" -B "${PROJECT_SOURCE_DIR}/cmake/audit_consumer.py"
      --build-dir "${CMAKE_BINARY_DIR}" --sdk "${KALAM_SYSTEMC_PREFIX_REAL}"
      --source "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp"
    VERBATIM)
  add_dependencies(kalam-vp-sim kalam_vp_sim_headers)
endif()
