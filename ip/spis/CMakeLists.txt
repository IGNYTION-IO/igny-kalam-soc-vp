# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-01
# Description : Build for the SPI slave core and its UT/LT views.
# =============================================================================
# SPI slave: the functional core (uses the generated register IDs) and its UT/LT views, which are
# devices on an SPI master's transaction-level bus and drive the boot port (no generated header
# reaches the views: they link only the bank API through the core's public interface).
add_library(kalam_ip_spis_core STATIC src/spis_core.cpp)
target_include_directories(kalam_ip_spis_core PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_ip_spis_core PUBLIC kalam_ip_engine PRIVATE kalam_regs_generated)
kalam_ip_flags(kalam_ip_spis_core)

add_library(kalam_ip_spis STATIC src/spis_views.cpp)
target_link_libraries(kalam_ip_spis PUBLIC kalam_ip_spis_core kalam_spi_bus kalam_ip_view)
kalam_ip_flags(kalam_ip_spis)
