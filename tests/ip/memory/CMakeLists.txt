# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-26
# Description : Test targets for the memories.
# =============================================================================
kalam_ip_test(memory_core_engine_test SOURCES core_engine_test.cpp LIBS kalam_ip_memory_core)
kalam_ip_test(memory_views_test SOURCES views_test.cpp LIBS kalam_ip_memory)
