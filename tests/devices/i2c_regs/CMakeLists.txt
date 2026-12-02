# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Tests for the I2C register test device.
# =============================================================================
kalam_ip_test(i2c_regs_test SOURCES i2c_regs_test.cpp
  LIBS kalam_dev_i2c_regs kalam_ip_i2cm kalam_regs_generated)
