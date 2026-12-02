# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-30
# Description : Standalone reusable remote protocol build.
# =============================================================================
cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(RiscvProtocolTests LANGUAGES CXX)
  enable_testing()
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT TARGET riscv_rsp)
  add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../debug/rsp" rsp)
endif()
option(RSP_SANITIZE "Enable address and undefined-behavior sanitizers" OFF)
if(RSP_SANITIZE)
  target_compile_options(riscv_rsp PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(riscv_rsp PUBLIC -fsanitize=address,undefined)
endif()
foreach(part frame schema session)
  add_executable(rsp_${part}_test ${part}_test.cpp)
  target_link_libraries(rsp_${part}_test PRIVATE riscv_rsp)
  target_compile_options(rsp_${part}_test PRIVATE -Wall -Wextra -Werror)
  add_test(NAME rsp_${part} COMMAND rsp_${part}_test)
endforeach()
if(TARGET riscv_rsp_tcp)
  add_executable(rsp_transport_test transport_test.cpp)
  target_link_libraries(rsp_transport_test PRIVATE riscv_rsp_tcp)
  target_compile_options(rsp_transport_test PRIVATE -Wall -Wextra -Werror)
  add_test(NAME rsp_transport COMMAND rsp_transport_test)
  add_executable(rsp_synthetic_server synthetic_server.cpp)
  target_link_libraries(rsp_synthetic_server PRIVATE riscv_rsp_tcp)
  target_compile_options(rsp_synthetic_server PRIVATE -Wall -Wextra -Werror)
endif()
