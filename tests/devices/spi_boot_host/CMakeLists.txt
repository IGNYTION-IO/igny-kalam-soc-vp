# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-02
# Description : Build for the SPI boot host device test.
# =============================================================================
kalam_ip_test(spi_boot_host_test SOURCES boot_host_test.cpp
  LIBS kalam_dev_spi_boot_host kalam_dev_spi_loopback kalam_ip_spis kalam_ip_memory
       kalam_regs_generated)
