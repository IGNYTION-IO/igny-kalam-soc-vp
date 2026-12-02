# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Build target for the KSB pin-to-TLM adapter.
# =============================================================================
if(NOT TARGET kalam_ip_view OR NOT TARGET SystemC::cci)
  message(FATAL_ERROR "KSB adapter requires the managed SystemC SDK and shared IP view target")
endif()
add_library(kalam_ksb_pins INTERFACE)
target_compile_features(kalam_ksb_pins INTERFACE cxx_std_17)
target_include_directories(kalam_ksb_pins INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include" "${CMAKE_CURRENT_LIST_DIR}/../include")
target_link_libraries(kalam_ksb_pins INTERFACE kalam_ip_view ${CMAKE_DL_LIBS})
target_compile_definitions(kalam_ksb_pins INTERFACE KALAM_EXPECTED_SDK="${KALAM_SYSTEMC_PREFIX_REAL}")
