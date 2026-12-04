// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : blocks.hpp
// Created     : 2026-12-03
// Description : Combinational CPU block interfaces and view selection.
// =============================================================================
#pragma once
#include <cstdint>

namespace kalam::cpu {

enum class block_view : std::uint8_t { model, rtl, shadow };

struct alu_adder_rtl {
    virtual ~alu_adder_rtl() = default;
    virtual std::uint32_t sum(std::uint32_t a, std::uint32_t b, bool sub) = 0;
};

struct br_cmp_rtl {
    virtual ~br_cmp_rtl() = default;
    virtual bool taken(std::uint32_t a, std::uint32_t b, std::uint32_t op) = 0;
};

}
