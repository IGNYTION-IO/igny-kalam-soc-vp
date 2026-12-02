# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : CMakeLists.txt
# Created     : 2026-11-14
# Description : Test targets for the GPIO block.
# =============================================================================
kalam_ip_test(gpio_core_engine_test SOURCES core_engine_test.cpp
  LIBS kalam_ip_gpio_core kalam_regs_generated)
kalam_ip_test(gpio_lt_test SOURCES lt_test.cpp LIBS kalam_ip_gpio kalam_regs_generated)
kalam_ip_test(gpio_ut_params_test SOURCES ut_params_test.cpp LIBS kalam_ip_gpio kalam_regs_generated)
kalam_ip_test(gpio_datasheet_test SOURCES datasheet_test.cpp LIBS kalam_regs_generated)
target_compile_definitions(gpio_datasheet_test PRIVATE KALAM_VP_ROOT="${KALAM_VP_ROOT}")

# Configuration identity end to end (C6.5): once against the default generated headers, once
# against a variant generated here by the repository's generator, outside the source tree.
kalam_ip_test(gpio_identity_default_test SOURCES identity_test.cpp
  LIBS kalam_ip_gpio kalam_regs_generated)
target_compile_definitions(gpio_identity_default_test PRIVATE KALAM_TEST_EXPECT_VARIANT=0)

set(KALAM_VARIANT_DIR "${CMAKE_CURRENT_BINARY_DIR}/variant")
file(REMOVE_RECURSE "${KALAM_VARIANT_DIR}")
execute_process(
  COMMAND "${KALAM_PYTHON}" -E -s -B "${KALAM_VP_ROOT}/spec/generate.py"
          --config "${CMAKE_CURRENT_LIST_DIR}/variant.json" --out "${KALAM_VARIANT_DIR}"
  RESULT_VARIABLE gen_rc OUTPUT_VARIABLE gen_out ERROR_VARIABLE gen_err)
if(NOT gen_rc EQUAL 0)
  message(FATAL_ERROR "variant generation failed (${gen_rc}): ${gen_out}${gen_err}")
endif()
file(GLOB gen_inputs "${KALAM_VP_ROOT}/spec/*.py" "${KALAM_VP_ROOT}/spec/regmap.yaml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_LIST_DIR}/variant.json" ${gen_inputs})
kalam_manifest_identity("${KALAM_VARIANT_DIR}/spec/generated/manifest.json" KALAM_VARIANT)
kalam_ip_test(gpio_identity_variant_test SOURCES identity_test.cpp IDENTITY KALAM_VARIANT
  LIBS kalam_ip_gpio kalam_regs_api)
target_include_directories(gpio_identity_variant_test PRIVATE
  "${KALAM_VARIANT_DIR}/spec/generated/include")
target_compile_definitions(gpio_identity_variant_test PRIVATE KALAM_TEST_EXPECT_VARIANT=1)
