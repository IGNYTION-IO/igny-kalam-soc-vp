# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-01
# Description : Build for the I2C slave core and its UT/LT views.
# =============================================================================
# I2C slave: the functional core (uses the generated register IDs) and its UT/LT views, which are
# devices on the I2C master's transaction-level bus (no generated header reaches the views: they
# link only the bank API through the core's public interface).
add_library(kalam_ip_i2cs_core STATIC src/i2cs_core.cpp)
target_include_directories(kalam_ip_i2cs_core PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
target_link_libraries(kalam_ip_i2cs_core PUBLIC kalam_ip_engine PRIVATE kalam_regs_generated)
kalam_ip_flags(kalam_ip_i2cs_core)

add_library(kalam_ip_i2cs STATIC src/i2cs_views.cpp)
target_link_libraries(kalam_ip_i2cs PUBLIC kalam_ip_i2cs_core kalam_i2c_bus kalam_ip_view)
kalam_ip_flags(kalam_ip_i2cs)
