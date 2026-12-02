# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-26
# Description : Build for the memory cores and their UT/LT views.
# =============================================================================
# Memories: functional cores (no generated header: a memory has no registers) and their UT/LT views.
add_library(kalam_ip_memory_core STATIC src/memory_core.cpp)
target_include_directories(kalam_ip_memory_core PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_ip_memory_core PUBLIC kalam_ip_engine)
kalam_ip_flags(kalam_ip_memory_core)

add_library(kalam_ip_memory STATIC src/memory_views.cpp)
target_link_libraries(kalam_ip_memory PUBLIC kalam_ip_memory_core kalam_ip_view)
kalam_ip_flags(kalam_ip_memory)
