# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-01
# Description : Tests for the I2C slave.
# =============================================================================
kalam_ip_test(i2cs_core_engine_test SOURCES core_engine_test.cpp
  LIBS kalam_ip_i2cs_core kalam_regs_generated)
kalam_ip_test(i2cs_views_test SOURCES views_test.cpp
  LIBS kalam_ip_i2cs kalam_ip_i2cm kalam_regs_generated)
kalam_ip_test(i2cs_datasheet_test SOURCES datasheet_test.cpp LIBS kalam_regs_generated)
target_compile_definitions(i2cs_datasheet_test PRIVATE KALAM_VP_ROOT="${KALAM_VP_ROOT}")
