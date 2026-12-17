# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-02
# Description : Build for the SPI boot host test device.
# =============================================================================
add_library(kalam_dev_spi_boot_host INTERFACE)
target_include_directories(kalam_dev_spi_boot_host INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_dev_spi_boot_host INTERFACE kalam_spi_bus)
