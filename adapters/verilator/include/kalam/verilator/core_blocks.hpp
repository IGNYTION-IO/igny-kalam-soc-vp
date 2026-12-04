// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_blocks.hpp
// Created     : 2026-12-03
// Description : Factories for Verilated CPU blocks.
// =============================================================================
#pragma once

#include <kalam/cpu/blocks.hpp>
#include <memory>

namespace kalam::rtl {
std::unique_ptr<cpu::alu_adder_rtl> make_alu_adder();
std::unique_ptr<cpu::br_cmp_rtl> make_br_cmp();
}
