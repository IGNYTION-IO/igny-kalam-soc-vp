# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-26
# Description : Build for the KSB address decoder core and its UT/LT views.
# =============================================================================
# KSB address decoder (B10): the selection and unmapped answer (no generated header: the decoder has
# no registers) and its UT/LT views.
add_library(kalam_ip_ksb_decoder_core STATIC src/decoder_core.cpp)
target_include_directories(kalam_ip_ksb_decoder_core PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_ip_ksb_decoder_core PUBLIC kalam_ip_engine)
kalam_ip_flags(kalam_ip_ksb_decoder_core)

add_library(kalam_ip_ksb_decoder STATIC src/decoder_views.cpp)
target_link_libraries(kalam_ip_ksb_decoder PUBLIC kalam_ip_ksb_decoder_core kalam_ip_view)
kalam_ip_flags(kalam_ip_ksb_decoder)
