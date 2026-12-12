// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : imm_gen.cpp
// Created     : 2026-12-04
// Description : Verilated immediate generator adapter.
// =============================================================================
#include <kalam/verilator/core_blocks.hpp>
#include "V_kalam_imm_gen.h"

namespace kalam::rtl {
namespace {
class imm_gen_adapter final : public cpu::imm_gen_rtl {
public:
    imm_gen_adapter() {
        context_.threads(1);
        model_ = std::make_unique<V_kalam_imm_gen>(&context_);
    }

    std::uint32_t imm(std::uint32_t insn, std::uint32_t type) override {
        model_->insn_i = insn;
        model_->imm_type_i = type;
        model_->eval();
        return model_->imm_o;
    }

private:
    VerilatedContext context_;
    std::unique_ptr<V_kalam_imm_gen> model_;
};
}

std::unique_ptr<cpu::imm_gen_rtl> make_imm_gen() {
    return std::make_unique<imm_gen_adapter>();
}
}
