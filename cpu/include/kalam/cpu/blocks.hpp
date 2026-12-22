// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : blocks.hpp
// Created     : 2026-12-03
// Description : CPU block interfaces and view selection.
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

struct alu_rtl {
    virtual ~alu_rtl() = default;
    virtual std::uint32_t res(std::uint32_t a, std::uint32_t b, std::uint32_t op) = 0;
};

struct imm_gen_rtl {
    virtual ~imm_gen_rtl() = default;
    virtual std::uint32_t imm(std::uint32_t insn, std::uint32_t type) = 0;
};

struct pc_unit_rtl {
    struct inputs { std::uint32_t ctrl; bool br_taken; std::uint32_t imm, alu_res; };
    struct decision { std::uint32_t pc4; bool misaligned; };
    struct state { std::uint32_t pc; bool halted; };
    virtual ~pc_unit_rtl() = default;
    virtual state now() const = 0;
    virtual decision decide(const inputs&) = 0;
    virtual state edge(bool held, bool halt, const inputs&) = 0;
};

}
