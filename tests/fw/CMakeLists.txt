# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-12-11
# Description : Run the GPIO board demos and the Week 1 program on the simulator.
# =============================================================================
# The demo checks build fw/demos with the managed firmware tools and run them on this build's
# simulator, with scripted presses only: no wall-clock pacing decides the verdict.
if(TARGET kalam-vp-sim)
  add_test(NAME fw_demos
    COMMAND "${KALAM_PYTHON}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/demos/run_checks.py"
      --simulator $<TARGET_FILE:kalam-vp-sim>)
  set_tests_properties(fw_demos PROPERTIES LABELS fw TIMEOUT 300)
  # The Week 1 lab's split adder with a correct adder (docs/WEEK1_LAB.md, part 6) needs a simulator of
  # its own. The first run builds it in this build directory; later runs reuse it.
  add_test(NAME fw_week1_split
    COMMAND "${KALAM_PYTHON}" -I -B "${CMAKE_CURRENT_SOURCE_DIR}/demos/run_checks.py"
      --week1-split "${CMAKE_CURRENT_BINARY_DIR}/week1-split" --like "${CMAKE_BINARY_DIR}")
  set_tests_properties(fw_week1_split PROPERTIES LABELS fw TIMEOUT 900)
endif()
