// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-26
// Description : Platform test: generated chip identity.
// =============================================================================
#include <kalam/platform/configuration.hpp>
#include <kalam/adapters/sdk.hpp>
#include <iostream>

int sc_main(int argc, char** argv) {
    kalam::adapters::require_admitted_runtime();
    const auto identity = kalam::platform::generated_identity();
    const cci::cci_value label(identity.label);
    if (std::string(label.get_string()) != identity.label) return 1;
    if (argc != 4 || identity.label != argv[1] || identity.config_sha256 != argv[2] ||
        identity.variant != (std::string(argv[3]) == "true")) return 1;
    std::cout << "GENERATED_IDENTITY_PASS\n";
    return 0;
}
