// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : decoder.cpp
// Created     : 2026-12-15
// Description : Instruction encoding and control-port checks for the RTL decoder.
// =============================================================================
#include "V_kalam_decoder.h"

#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using word = std::uint32_t;

// CORE-03, CORE-08, CORE-09 and CORE-12 define the accepted encodings.
// Control values use the datapath in Arch-VP section 3 and the rv32i_pkg ABI.
constexpr word opcode_mask = 0x7f;
constexpr word funct3_mask = 0x707f;
constexpr word funct7_mask = 0xfe00707f;
constexpr word whole_word = 0xffffffffu;

constexpr word write_rd = 1u << 25;
constexpr word src_pc = 1u << 23;
constexpr word src_zero = 2u << 23;
constexpr word src_imm = 1u << 22;
constexpr word imm_s = 1u << 15;
constexpr word imm_b = 2u << 15;
constexpr word imm_u = 3u << 15;
constexpr word imm_j = 4u << 15;
constexpr word wb_mem = 1u << 13;
constexpr word wb_pc4 = 2u << 13;
constexpr word mem_re = 1u << 12;
constexpr word mem_we = 1u << 11;
constexpr word mem_unsigned = 1u << 8;
constexpr word branch = 1u << 7;
constexpr word jal = 1u << 3;
constexpr word jalr = 1u << 2;
constexpr word illegal = 1u << 1;
constexpr word halt_req = 1u;

enum class Alu : word { add, sub, sll, slt, sltu, xor_, srl, sra, or_, and_ };

constexpr word alu(Alu op) { return static_cast<word>(op) << 18; }
constexpr word size(word encoding) { return encoding << 9; }
constexpr word condition(word funct3) { return funct3 << 4; }

struct Rule {
    const char* mnemonic;
    word mask;
    word encoding;
    word control;
};

constexpr Rule instruction(const char* mnemonic, word opcode, word control) {
    return {mnemonic, opcode_mask, opcode, control};
}
constexpr Rule instruction(const char* mnemonic, word opcode, word funct3, word control) {
    return {mnemonic, funct3_mask, opcode | (funct3 << 12), control};
}
constexpr Rule instruction(const char* mnemonic, word opcode, word funct3, word funct7, word control) {
    return {mnemonic, funct7_mask, opcode | (funct3 << 12) | (funct7 << 25), control};
}

constexpr word load = write_rd | src_imm | wb_mem | mem_re;
constexpr word store = src_imm | imm_s | mem_we;
constexpr word br = imm_b | branch;
constexpr word alu_imm = write_rd | src_imm;
constexpr Rule rules[]{
    instruction("LUI",    0x37, write_rd | src_zero | src_imm | imm_u),
    instruction("AUIPC",  0x17, write_rd | src_pc | src_imm | imm_u),
    instruction("JAL",    0x6f, write_rd | imm_j | wb_pc4 | jal),
    instruction("JALR",   0x67, 0, write_rd | src_imm | wb_pc4 | jalr),
    instruction("BEQ",    0x63, 0, br | condition(0)),
    instruction("BNE",    0x63, 1, br | condition(1)),
    instruction("BLT",    0x63, 4, br | condition(4)),
    instruction("BGE",    0x63, 5, br | condition(5)),
    instruction("BLTU",   0x63, 6, br | condition(6)),
    instruction("BGEU",   0x63, 7, br | condition(7)),
    instruction("LB",     0x03, 0, load),
    instruction("LH",     0x03, 1, load | size(1)),
    instruction("LW",     0x03, 2, load | size(2)),
    instruction("LBU",    0x03, 4, load | mem_unsigned),
    instruction("LHU",    0x03, 5, load | size(1) | mem_unsigned),
    instruction("SB",     0x23, 0, store),
    instruction("SH",     0x23, 1, store | size(1)),
    instruction("SW",     0x23, 2, store | size(2)),
    instruction("ADDI",   0x13, 0, alu_imm),
    instruction("SLTI",   0x13, 2, alu_imm | alu(Alu::slt)),
    instruction("SLTIU",  0x13, 3, alu_imm | alu(Alu::sltu)),
    instruction("XORI",   0x13, 4, alu_imm | alu(Alu::xor_)),
    instruction("ORI",    0x13, 6, alu_imm | alu(Alu::or_)),
    instruction("ANDI",   0x13, 7, alu_imm | alu(Alu::and_)),
    instruction("SLLI",   0x13, 1, 0x00, alu_imm | alu(Alu::sll)),
    instruction("SRLI",   0x13, 5, 0x00, alu_imm | alu(Alu::srl)),
    instruction("SRAI",   0x13, 5, 0x20, alu_imm | alu(Alu::sra)),
    instruction("ADD",    0x33, 0, 0x00, write_rd),
    instruction("SUB",    0x33, 0, 0x20, write_rd | alu(Alu::sub)),
    instruction("SLL",    0x33, 1, 0x00, write_rd | alu(Alu::sll)),
    instruction("SLT",    0x33, 2, 0x00, write_rd | alu(Alu::slt)),
    instruction("SLTU",   0x33, 3, 0x00, write_rd | alu(Alu::sltu)),
    instruction("XOR",    0x33, 4, 0x00, write_rd | alu(Alu::xor_)),
    instruction("SRL",    0x33, 5, 0x00, write_rd | alu(Alu::srl)),
    instruction("SRA",    0x33, 5, 0x20, write_rd | alu(Alu::sra)),
    instruction("OR",     0x33, 6, 0x00, write_rd | alu(Alu::or_)),
    instruction("AND",    0x33, 7, 0x00, write_rd | alu(Alu::and_)),
    instruction("FENCE",  0x0f, 0, 0u),
    {"ECALL", whole_word, 0x00000073, halt_req},
    {"EBREAK", whole_word, 0x00100073, halt_req},
};
static_assert(sizeof(rules) / sizeof(rules[0]) == 40);

struct Field {
    const char* name;
    unsigned bit;
    word mask;
};
constexpr Field fields[]{
    {"reg_we", 25, 1}, {"alu_src_a", 23, 3}, {"alu_src_b", 22, 1}, {"alu_op", 18, 15},
    {"imm_type", 15, 7}, {"wb_sel", 13, 3}, {"mem_re", 12, 1}, {"mem_we", 11, 1},
    {"mem_size", 9, 3}, {"mem_unsigned", 8, 1}, {"branch", 7, 1}, {"br_op", 4, 7},
    {"jal", 3, 1}, {"jalr", 2, 1}, {"illegal", 1, 1}, {"halt_req", 0, 1},
};

void check(V_kalam_decoder& rtl, word insn, const char* mnemonic, word expected) {
    rtl.insn_i = insn;
    rtl.eval();
    const auto verify = [&](const char* port, word actual, word reference) {
        if (actual == reference) return;
        std::cerr << "decoder." << port << " " << mnemonic << " insn=0x" << std::hex << insn
                  << " rtl=0x" << actual << " expected=0x" << reference << '\n';
        throw std::runtime_error("decoder output mismatch");
    };
    verify("rs1_o", rtl.rs1_o, (insn >> 15) & 31u);
    verify("rs2_o", rtl.rs2_o, (insn >> 20) & 31u);
    verify("rd_o", rtl.rd_o, (insn >> 7) & 31u);
    for (const auto& field : fields)
        verify(field.name, (rtl.ctrl_o >> field.bit) & field.mask, (expected >> field.bit) & field.mask);
}

void check_encoding(V_kalam_decoder& rtl, word insn) {
    for (const auto& rule : rules) {
        if ((insn & rule.mask) == rule.encoding) {
            check(rtl, insn, rule.mnemonic, rule.control);
            return;
        }
    }
    check(rtl, insn, "illegal encoding", illegal);
}
} // namespace

int main() {
    V_kalam_decoder rtl;
    try {
        // Exercise each legal encoding with varying register indices and operand bits.
        for (const auto& rule : rules) {
            for (word r = 0; r < 32; ++r) {
                const word operands = (r << 7) | ((31u - r) << 15) | (((r + 13u) % 32u) << 20);
                check(rtl, rule.encoding | (operands & ~rule.mask), rule.mnemonic, rule.control);
            }
            check(rtl, rule.encoding | ~rule.mask, rule.mnemonic, rule.control);
        }
        for (word major = 0; major < 128; ++major)
            for (word f3 = 0; f3 < 8; ++f3)
                for (word f7 = 0; f7 < 128; ++f7)
                    check_encoding(rtl, major | (f3 << 12) | (f7 << 25));

        // The exact SYSTEM words are legal. Flip each operand bit around each.
        for (word system : {0x00000073u, 0x00100073u})
            for (unsigned bit = 7; bit < 32; ++bit)
                check_encoding(rtl, system ^ (1u << bit));

        constexpr int random_vectors = 1'000'000;
        std::mt19937 rng(0x000b3003u);
        for (int n = 0; n < random_vectors; ++n) check_encoding(rtl, rng());
        std::cout << "decoder: all 40 legal forms, opcode/funct3/funct7 sweep and "
                  << random_vectors << " random words passed\n";
    } catch (const std::runtime_error&) {
        return 1;
    }
    rtl.final();
}
