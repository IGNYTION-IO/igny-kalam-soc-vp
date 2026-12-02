# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-14
# Description : Build for the shared edge engine and the SystemC/TLM view base.
# =============================================================================
# Plain C++ edge engine (no SystemC) and the SystemC/TLM view base.
add_library(kalam_ip_engine STATIC src/engine.cpp)
target_include_directories(kalam_ip_engine PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_ip_engine PUBLIC kalam_regs_api)
kalam_ip_flags(kalam_ip_engine)

add_library(kalam_ip_view STATIC src/view.cpp)
target_link_libraries(kalam_ip_view PUBLIC kalam_ip_engine SystemC::cci)
kalam_ip_flags(kalam_ip_view)
