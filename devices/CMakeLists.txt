# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Build for the external device models used by the test benches.
# =============================================================================
# External device models for the test benches (UT/LT transaction level). Each is a SystemC
# component that binds to an IP's device port; none knows a platform.
if(NOT TARGET kalam_spi_bus)
  message(FATAL_ERROR "devices/: add ip/ before this directory")
endif()
add_subdirectory(spi_loopback)
add_subdirectory(i2c_regs)
add_subdirectory(spi_boot_host)
if(TARGET kalam_ip_gpio)
  add_subdirectory(board)
endif()
