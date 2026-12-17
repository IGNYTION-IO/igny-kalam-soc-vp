# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-27
# Description : Build for the device model tests.
# =============================================================================
# Device model tests. Built from the root build, or with the standalone tests/ip build, which
# defines kalam_ip_test and adds devices/.
if(NOT COMMAND kalam_ip_test)
  message(FATAL_ERROR "tests/devices/: configure through the root or the tests/ip build")
endif()
if(NOT DEFINED KALAM_DEFAULT_LABEL)
  # The root build adds this directory beside tests/ip, so the identity is read here too.
  get_filename_component(KALAM_VP_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
  kalam_manifest_identity("${KALAM_VP_ROOT}/spec/generated/manifest.json" KALAM_DEFAULT)
endif()
add_subdirectory(spi_loopback)
add_subdirectory(i2c_regs)
add_subdirectory(spi_boot_host)
