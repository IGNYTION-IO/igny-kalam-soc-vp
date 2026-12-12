# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-11
# Description : Register end-to-end demo board runner checks.
# =============================================================================
if(TARGET kalam-vp-sim)
  add_test(NAME vp_demo_board
    COMMAND "${KALAM_PYTHON}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/board_checks.py"
      --simulator $<TARGET_FILE:kalam-vp-sim> --build "${CMAKE_CURRENT_BINARY_DIR}/fw")
  set_tests_properties(vp_demo_board PROPERTIES LABELS vp TIMEOUT 90)
endif()
