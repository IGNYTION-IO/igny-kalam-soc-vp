// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : alu_adder.cpp
// Created     : 2026-12-03
// Description : Verilated ALU adder adapter.
// =============================================================================
#include <kalam/verilator/core_blocks.hpp>
#include "V_kalam_alu_adder.h"

namespace kalam::rtl {
namespace {
class alu_adder_adapter final : public cpu::alu_adder_rtl {
public:
    alu_adder_adapter() {
        context_.threads(1);
        model_ = std::make_unique<V_kalam_alu_adder>(&context_);
    }

    std::uint32_t sum(std::uint32_t a, std::uint32_t b, bool sub) override {
        model_->a_i = a;
        model_->b_i = b;
        model_->sub_i = sub;
        model_->eval();
        return model_->sum_o;
    }

private:
    VerilatedContext context_;
    std::unique_ptr<V_kalam_alu_adder> model_;
};
}

std::unique_ptr<cpu::alu_adder_rtl> make_alu_adder() {
    return std::make_unique<alu_adder_adapter>();
}
}
