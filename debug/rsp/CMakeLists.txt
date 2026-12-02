# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-30
# Description : Standalone reusable remote protocol build.
# =============================================================================
cmake_minimum_required(VERSION 3.24)
project(RiscvRemoteProtocol LANGUAGES CXX)
add_library(riscv_rsp STATIC src/frame.cpp src/schema.cpp src/session.cpp)
target_include_directories(riscv_rsp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(riscv_rsp PUBLIC cxx_std_17)
set_target_properties(riscv_rsp PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(riscv_rsp PRIVATE -Wall -Wextra -Werror)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_library(riscv_rsp_tcp STATIC src/tcp.cpp)
  target_link_libraries(riscv_rsp_tcp PUBLIC riscv_rsp)
  target_compile_options(riscv_rsp_tcp PRIVATE -Wall -Wextra -Werror)
endif()
