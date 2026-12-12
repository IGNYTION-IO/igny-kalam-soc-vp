# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-01
# Description : Link the debugger binding against the CPU and platform.
# =============================================================================
add_library(kalam_debug_binding STATIC binding.cpp)
target_include_directories(kalam_debug_binding PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(kalam_debug_binding PUBLIC riscv_rsp PRIVATE kalam_platform_decoder)
target_compile_features(kalam_debug_binding PUBLIC cxx_std_17)
target_compile_options(kalam_debug_binding PRIVATE -Wall -Wextra -Werror)

if(TARGET riscv_rsp_tcp)
  add_library(kalam_gdb_driver STATIC gdb_driver.cpp)
  target_include_directories(kalam_gdb_driver PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_link_libraries(kalam_gdb_driver PUBLIC kalam_platform_debug_session PRIVATE riscv_rsp_tcp)
  target_compile_features(kalam_gdb_driver PUBLIC cxx_std_17)
  target_compile_definitions(kalam_gdb_driver INTERFACE KALAM_HAS_GDB_DRIVER=1)
  target_compile_options(kalam_gdb_driver PRIVATE -Wall -Wextra -Werror)
endif()
