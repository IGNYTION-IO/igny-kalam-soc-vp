# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Build for the I2C master core and its UT/LT views.
# =============================================================================
# I2C master: the transaction-level I2C bus a device implements, the functional core (uses the
# generated register IDs) and its UT/LT views (no generated header reaches the views: they link
# only the bank API through the core's public interface).
add_library(kalam_i2c_bus INTERFACE)
target_include_directories(kalam_i2c_bus INTERFACE "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_i2c_bus INTERFACE SystemC::cci)

add_library(kalam_ip_i2cm_core STATIC src/i2cm_core.cpp)
target_include_directories(kalam_ip_i2cm_core PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_ip_i2cm_core PUBLIC kalam_ip_engine PRIVATE kalam_regs_generated)
kalam_ip_flags(kalam_ip_i2cm_core)

add_library(kalam_ip_i2cm STATIC src/i2cm_views.cpp)
target_link_libraries(kalam_ip_i2cm PUBLIC kalam_ip_i2cm_core kalam_i2c_bus kalam_ip_view)
kalam_ip_flags(kalam_ip_i2cm)
