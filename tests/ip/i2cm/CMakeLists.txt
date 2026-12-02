# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Tests for the I2C master.
# =============================================================================
kalam_ip_test(i2cm_core_engine_test SOURCES core_engine_test.cpp
  LIBS kalam_ip_i2cm_core kalam_regs_generated)
kalam_ip_test(i2cm_views_test SOURCES views_test.cpp LIBS kalam_ip_i2cm kalam_regs_generated)
kalam_ip_test(i2cm_datasheet_test SOURCES datasheet_test.cpp LIBS kalam_regs_generated)
target_compile_definitions(i2cm_datasheet_test PRIVATE KALAM_VP_ROOT="${KALAM_VP_ROOT}")
