# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Build for the SPI master core and its UT/LT views.
# =============================================================================
# SPI master: the transaction-level SPI bus a device implements, the functional core (uses the
# generated register IDs) and its UT/LT views (no generated header reaches the views: they link
# only the bank API through the core's public interface).
add_library(kalam_spi_bus INTERFACE)
target_include_directories(kalam_spi_bus INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_spi_bus INTERFACE SystemC::cci)

add_library(kalam_ip_spim_core STATIC src/spim_core.cpp)
target_include_directories(kalam_ip_spim_core PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_ip_spim_core PUBLIC kalam_ip_engine PRIVATE kalam_regs_generated)
kalam_ip_flags(kalam_ip_spim_core)

add_library(kalam_ip_spim STATIC src/spim_views.cpp)
target_link_libraries(kalam_ip_spim PUBLIC kalam_ip_spim_core kalam_spi_bus kalam_ip_view)
kalam_ip_flags(kalam_ip_spim)
