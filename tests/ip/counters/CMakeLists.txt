# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-14
# Description : Test targets for the counters block.
# =============================================================================
kalam_ip_test(counters_core_engine_test SOURCES core_engine_test.cpp
  LIBS kalam_ip_counters_core kalam_regs_generated)
kalam_ip_test(counters_views_test SOURCES views_test.cpp LIBS kalam_ip_counters kalam_regs_generated)
kalam_ip_test(counters_datasheet_test SOURCES datasheet_test.cpp LIBS kalam_regs_generated)
target_compile_definitions(counters_datasheet_test PRIVATE KALAM_VP_ROOT="${KALAM_VP_ROOT}")
