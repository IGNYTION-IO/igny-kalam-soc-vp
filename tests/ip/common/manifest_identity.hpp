// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : manifest_identity.hpp
// Created     : 2026-11-14
// Description : Configuration identity supplied to IP views in tests.
// =============================================================================
// The configuration identity a platform supplies to every IP view (contract C6, agreement A7).
// tests/ip/CMakeLists.txt reads it from the generated manifest at configure time and passes it as
// compile definitions, so the identity travels end to end: generator -> manifest -> view -> stats.
#pragma once
#include <kalam/ip/view.hpp>

#if !defined(KALAM_TEST_CONFIG_LABEL) || !defined(KALAM_TEST_CONFIG_SHA256) || \
    !defined(KALAM_TEST_CONFIG_VARIANT)
#error "configure tests/ip with CMake: the manifest identity is passed as compile definitions"
#endif

namespace kalam::test {

inline kalam::ip::config_identity manifest_identity() {
    return {KALAM_TEST_CONFIG_LABEL, KALAM_TEST_CONFIG_SHA256, KALAM_TEST_CONFIG_VARIANT != 0};
}

} // namespace kalam::test
