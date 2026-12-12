// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : alu_imm.cpp
// Created     : 2026-12-04
// Description : Functional checks for the RTL ALU and immediate generator.
// =============================================================================
#include <kalam/verilator/core_blocks.hpp>
#include <array>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>

namespace {
using word = std::uint32_t;
constexpr int random_vectors = 1'000'000;

bool check(const char* port, word select, word a, word b, word actual, word expected) {
    if (actual == expected) return true;
    std::cerr << port << " selector=" << select << std::hex << " a=0x" << a << " b=0x" << b
              << " rtl=0x" << actual << " expected=0x" << expected << '\n';
    return false;
}

#if defined(KALAM_HAS_RTL_ALU)
word reference_alu(word a, word b, word op) {
    constexpr word sign = 0x80000000u;
    const auto shift = b % 32;
    switch (op) {
    case 0: return a + b;
    case 1: return a - b;
    case 2: return a << shift;
    case 3: return (a ^ sign) < (b ^ sign);
    case 4: return a < b;
    case 5: return a ^ b;
    case 6: return a >> shift;
    case 7: return (a & sign) ? ~(~a >> shift) : a >> shift;
    case 8: return a | b;
    case 9: return a & b;
    default: return 0;
    }
}

bool check_alu() {
    auto alu = kalam::rtl::make_alu();
    const auto verify = [&](word a, word b) {
        for (word op = 0; op < 16; ++op) {
            if (!check("alu.res_o", op, a, b, alu->res(a, b, op), reference_alu(a, b, op)))
                return false;
        }
        return true;
    };

    constexpr std::array<word, 12> edges{0, 1, 2, 31, 32, 33, 0x7fffffffu, 0x80000000u,
                                        0x80000001u, 0xaaaaaaaau, 0x55555555u, 0xffffffffu};
    for (word a : edges) {
        for (word b : edges)
            if (!verify(a, b)) return false;
        for (word shift = 0; shift < 32; ++shift)
            if (!verify(a, shift) || !verify(a, 0xffffffe0u | shift)) return false;
    }
    std::mt19937 rng(0xdec09006u);
    for (int i = 0; i < random_vectors; ++i) {
        const word a = rng();
        const word b = rng();
        if (!verify(a, b)) return false;
    }
    return true;
}
#endif

#if defined(KALAM_HAS_RTL_IMM_GEN)
word sign_extend(word value, word sign) {
    return (value ^ sign) - sign;
}

word reference_imm(word insn, word type) {
    switch (type) {
    case 0: return sign_extend(insn >> 20, 0x800u);
    case 1: return sign_extend(((insn >> 20) & 0xfe0u) | ((insn >> 7) & 0x1fu), 0x800u);
    case 2: return sign_extend(((insn >> 19) & 0x1000u) | ((insn << 4) & 0x800u)
                                  | ((insn >> 20) & 0x7e0u) | ((insn >> 7) & 0x1eu), 0x1000u);
    case 3: return insn & 0xfffff000u;
    case 4: return sign_extend(((insn >> 11) & 0x100000u) | (insn & 0xff000u)
                                  | ((insn >> 9) & 0x800u) | ((insn >> 20) & 0x7feu), 0x100000u);
    default: return 0;
    }
}

bool check_imm() {
    auto imm = kalam::rtl::make_imm_gen();
    const auto verify = [&](word insn) {
        for (word type = 0; type < 8; ++type) {
            if (!check("imm_gen.imm_o", type, insn, 0, imm->imm(insn, type), reference_imm(insn, type)))
                return false;
        }
        return true;
    };

    if (!verify(0) || !verify(0xffffffffu)) return false;
    for (word bit = 0; bit < 32; ++bit)
        if (!verify(word{1} << bit) || !verify(~(word{1} << bit))) return false;
    std::mt19937 rng(0xdec09004u);
    for (int i = 0; i < random_vectors; ++i)
        if (!verify(rng())) return false;
    return true;
}
#endif
}

int main() {
#if defined(KALAM_HAS_RTL_ALU)
    if (!check_alu()) return 1;
    std::cout << "alu.res_o matched on directed inputs and " << random_vectors << " random pairs\n";
#endif
#if defined(KALAM_HAS_RTL_IMM_GEN)
    if (!check_imm()) return 1;
    std::cout << "imm_gen.imm_o matched on directed inputs and " << random_vectors << " random words\n";
#endif
}
