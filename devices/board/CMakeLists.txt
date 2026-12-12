# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-11
# Description : Build for the GPIO demo board.
# =============================================================================
add_library(kalam_dev_board INTERFACE)
target_include_directories(kalam_dev_board INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_dev_board INTERFACE kalam_ip_gpio)
