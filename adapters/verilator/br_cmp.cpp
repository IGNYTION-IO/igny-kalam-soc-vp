// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : br_cmp.cpp
// Created     : 2026-12-03
// Description : Verilated branch comparator adapter.
// =============================================================================
#include <kalam/verilator/core_blocks.hpp>
#include "V_kalam_br_cmp.h"

namespace kalam::rtl {
namespace {
class br_cmp_adapter final : public cpu::br_cmp_rtl {
public:
    br_cmp_adapter() {
        context_.threads(1);
        model_ = std::make_unique<V_kalam_br_cmp>(&context_);
    }

    bool taken(std::uint32_t a, std::uint32_t b, std::uint32_t op) override {
        model_->a_i = a;
        model_->b_i = b;
        model_->op_i = static_cast<std::uint8_t>(op);
        model_->eval();
        return model_->taken_o;
    }

private:
    VerilatedContext context_;
    std::unique_ptr<V_kalam_br_cmp> model_;
};
}

std::unique_ptr<cpu::br_cmp_rtl> make_br_cmp() {
    return std::make_unique<br_cmp_adapter>();
}
}
