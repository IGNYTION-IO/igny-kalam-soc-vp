# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Build for the SPI master tests.
# =============================================================================
kalam_ip_test(spim_core_engine_test SOURCES core_engine_test.cpp
  LIBS kalam_ip_spim_core kalam_regs_generated)
kalam_ip_test(spim_views_test SOURCES views_test.cpp LIBS kalam_ip_spim kalam_regs_generated)
kalam_ip_test(spim_datasheet_test SOURCES datasheet_test.cpp LIBS kalam_regs_generated)
target_compile_definitions(spim_datasheet_test PRIVATE KALAM_VP_ROOT="${KALAM_VP_ROOT}")
