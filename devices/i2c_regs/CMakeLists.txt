# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Build for the I2C register test device.
# =============================================================================
add_library(kalam_dev_i2c_regs INTERFACE)
target_include_directories(kalam_dev_i2c_regs INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_dev_i2c_regs INTERFACE kalam_i2c_bus)
