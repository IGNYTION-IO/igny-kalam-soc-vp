# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-03
# Description : The core-block acceptance harness's self-test.
# =============================================================================
# The harness itself (acceptance.py) needs the kit and runs outside CTest; its self-test needs
# nothing but Python.
add_test(NAME core_blocks_acceptance_selftest
  COMMAND "${KALAM_PYTHON}" -I -B "${CMAKE_CURRENT_LIST_DIR}/test_acceptance.py")
