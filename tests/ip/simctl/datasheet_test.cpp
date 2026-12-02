// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : datasheet_test.cpp
// Created     : 2026-11-14
// Description : Simulation control datasheet register table matches the descriptors.
// =============================================================================
// The simulation control datasheet's register section equals the table rendered from describe().
#include "../common/check.hpp"
#include "../common/regdoc.hpp"

#include <kalam/regs/generated/banks.hpp>

#include <iostream>

TEST_CASE("Datasheet registers section is rendered from describe()") {
    const std::string path = std::string(KALAM_VP_ROOT) + "/ip/simctl/datasheet.md";
    const auto have = kalam::test::datasheet_section(path, "registers");
    const auto want = kalam::test::render_registers(kalam::regs::generated::soc_simctl0);
    CHECK(have == want);
    if (have != want) std::cerr << "--- expected section ---\n" << want;
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
