# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-14
# Description : Build for the counters core and its UT/LT views.
# =============================================================================
# Counters: functional core (uses the generated register IDs) and its UT/LT views (no generated
# header reaches the views: they link only the bank API through the core's public interface).
add_library(kalam_ip_counters_core STATIC src/counters_core.cpp)
target_include_directories(kalam_ip_counters_core PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_ip_counters_core PUBLIC kalam_ip_engine PRIVATE kalam_regs_generated)
kalam_ip_flags(kalam_ip_counters_core)

add_library(kalam_ip_counters STATIC src/counters_views.cpp)
target_link_libraries(kalam_ip_counters PUBLIC kalam_ip_counters_core kalam_ip_view)
kalam_ip_flags(kalam_ip_counters)
