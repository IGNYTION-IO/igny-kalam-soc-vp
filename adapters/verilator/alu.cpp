// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : alu.cpp
// Created     : 2026-12-04
// Description : Verilated ALU adapter.
// =============================================================================
#include <kalam/verilator/core_blocks.hpp>
#include "V_kalam_alu.h"

namespace kalam::rtl {
namespace {
class alu_adapter final : public cpu::alu_rtl {
public:
    alu_adapter() {
        context_.threads(1);
        model_ = std::make_unique<V_kalam_alu>(&context_);
    }

    std::uint32_t res(std::uint32_t a, std::uint32_t b, std::uint32_t op) override {
        model_->a_i = a;
        model_->b_i = b;
        model_->op_i = op;
        model_->eval();
        return model_->res_o;
    }

private:
    VerilatedContext context_;
    std::unique_ptr<V_kalam_alu> model_;
};
}

std::unique_ptr<cpu::alu_rtl> make_alu() {
    return std::make_unique<alu_adapter>();
}
}
