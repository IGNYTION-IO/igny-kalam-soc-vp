# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-11
# Description : Run the GPIO board demos on the simulator.
# =============================================================================
# The demo checks build fw/demos with the managed firmware tools and run them on this build's
# simulator, with scripted presses only: no wall-clock pacing decides the verdict.
if(TARGET kalam-vp-sim)
  add_test(NAME fw_demos
    COMMAND "${KALAM_PYTHON}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/demos/run_checks.py"
      --simulator $<TARGET_FILE:kalam-vp-sim>)
  set_tests_properties(fw_demos PROPERTIES LABELS fw TIMEOUT 300)
endif()
