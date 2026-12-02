# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Build for the SPI loopback device test.
# =============================================================================
kalam_ip_test(spi_loopback_test SOURCES loopback_test.cpp
  LIBS kalam_dev_spi_loopback kalam_ip_spim kalam_regs_generated)
