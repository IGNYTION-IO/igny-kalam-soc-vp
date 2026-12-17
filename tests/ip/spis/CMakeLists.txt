# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-01
# Description : Tests for the SPI slave.
# =============================================================================
kalam_ip_test(spis_core_engine_test SOURCES core_engine_test.cpp
  LIBS kalam_ip_spis_core kalam_regs_generated)
kalam_ip_test(spis_views_test SOURCES views_test.cpp
  LIBS kalam_ip_spis kalam_ip_spim kalam_ip_memory kalam_regs_generated)
kalam_ip_test(spis_datasheet_test SOURCES datasheet_test.cpp LIBS kalam_regs_generated)
target_compile_definitions(spis_datasheet_test PRIVATE KALAM_VP_ROOT="${KALAM_VP_ROOT}")
