// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-12-03
// Description : Functional checks for the RTL adder and branch comparator.
// =============================================================================
#include <kalam/verilator/core_blocks.hpp>

#include <array>
#include <cstdint>
#include <iostream>
#include <random>

namespace {
std::uint32_t model_sum(std::uint32_t a, std::uint32_t b, bool sub) {
    return sub ? a - b : a + b;
}

bool model_taken(std::uint32_t a, std::uint32_t b, std::uint32_t op) {
    // Flipping the sign bit orders two's-complement values as unsigned.
    constexpr std::uint32_t sign = 0x80000000u;
    switch (op) {
    case 0: return a == b;
    case 1: return a != b;
    case 4: return (a ^ sign) < (b ^ sign);
    case 5: return (a ^ sign) >= (b ^ sign);
    case 6: return a < b;
    case 7: return a >= b;
    default: return false;
    }
}

bool check(kalam::cpu::alu_adder_rtl& adder, kalam::cpu::br_cmp_rtl& branch,
           std::uint32_t a, std::uint32_t b) {
    for (bool sub : {false, true}) {
        const auto expected = model_sum(a, b, sub);
        const auto actual = adder.sum(a, b, sub);
        if (actual != expected) {
            std::cerr << "alu_adder.sum_o a=" << a << " b=" << b << " sub=" << sub
                      << " expected=" << expected << " actual=" << actual << '\n';
            return false;
        }
    }
    for (std::uint32_t op = 0; op < 8; ++op) {
        const bool expected = model_taken(a, b, op);
        const bool actual = branch.taken(a, b, op);
        if (actual != expected) {
            std::cerr << "br_cmp.taken_o a=" << a << " b=" << b << " op=" << op
                      << " expected=" << expected << " actual=" << actual << '\n';
            return false;
        }
    }
    return true;
}
}

int main() {
    auto adder = kalam::rtl::make_alu_adder();
    auto branch = kalam::rtl::make_br_cmp();
    constexpr std::array<std::uint32_t, 12> edges{
        0, 1, 2, 0x55555555u, 0x7ffffffeu, 0x7fffffffu, 0x80000000u,
        0x80000001u, 0xaaaaaaaau, 0xfffffffdu, 0xfffffffeu, 0xffffffffu
    };
    for (auto a : edges) {
        for (auto b : edges) {
            if (!check(*adder, *branch, a, b)) {
                return 1;
            }
        }
    }
    std::mt19937 random(0x4b414c41u);
    constexpr unsigned random_pairs = 1'000'000;
    for (unsigned i = 0; i < random_pairs; ++i) {
        const auto a = random();
        const auto b = random();
        if (!check(*adder, *branch, a, b)) {
            return 1;
        }
    }
    std::cout << "Core blocks matched on " << edges.size() * edges.size()
              << " edge pairs and " << random_pairs << " random pairs\n";
}
