// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : pc_unit.cpp
// Created     : 2026-12-15
// Description : Port-level checks for the clocked program counter.
// =============================================================================
#include "V_kalam_pc_unit.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using word = std::uint32_t;
constexpr int random_steps = 1'000'000;

enum class Flow { sequential, jal, jalr, branch };

// Packed ctrl_t fields as produced by the decoder for each instruction class.
constexpr word reg_we = 1u << 25;
constexpr word src_b_imm = 1u << 22;
constexpr word wb_pc4 = 2u << 13;
constexpr word jal = reg_we | wb_pc4 | (4u << 15) | (1u << 3);
constexpr word jalr = reg_we | src_b_imm | wb_pc4 | (1u << 2);
constexpr word branch = (2u << 15) | (1u << 7);
constexpr word illegal = 1u << 1;
constexpr word halt_req = 1u;
constexpr word load_half_unsigned = reg_we | src_b_imm | (1u << 13) | (1u << 12) | (1u << 9) | (1u << 8);
constexpr word store_word = src_b_imm | (1u << 15) | (1u << 11) | (2u << 9);
constexpr std::array<word, 6> sequential_ctrl{
    reg_we | (1u << 18),                              // SUB
    reg_we | (2u << 23) | src_b_imm | (3u << 15),     // LUI
    reg_we | (1u << 23) | src_b_imm | (3u << 15),     // AUIPC
    load_half_unsigned,                              // LHU
    store_word,                                      // SW
    0,                                               // FENCE
};

struct Inputs {
    Flow flow = Flow::sequential;
    word immediate = 0;
    word alu_result = 0;
    word branch_op = 0;
    bool taken = false;
    bool reset = false;
    bool hold = false;
    bool halt = false;
    word sequential = 0;
};

word control(const Inputs& in) {
    switch (in.flow) {
    case Flow::jal: return jal;
    case Flow::jalr: return jalr;
    case Flow::branch: return branch | (in.branch_op << 4);
    case Flow::sequential: return in.sequential;
    }
    throw std::logic_error("unknown control flow");
}

word following_pc(word pc, const Inputs& in) {
    switch (in.flow) {
    case Flow::jal: return pc + in.immediate;
    case Flow::jalr: return in.alu_result & 0xfffffffeu;
    case Flow::branch: if (in.taken) return pc + in.immediate; break;
    case Flow::sequential: break;
    }
    return pc + 4u;
}

bool misaligned_access(const Inputs& in) {
    return in.flow == Flow::sequential &&
           ((in.sequential == load_half_unsigned && in.alu_result % 2u != 0) ||
            (in.sequential == store_word && in.alu_result % 4u != 0));
}

void run(VerilatedContext& context, unsigned seed) {
    V_kalam_pc_unit rtl{&context};
    word pc = 0;
    bool halted = false;
    unsigned step = 0;
    const auto verify = [&](const Inputs& in, const char* phase) {
        const auto check = [&](const char* port, word actual, word expected) {
            if (actual == expected) return;
            std::cerr << "pc_unit." << port << " step=" << step << " phase=" << phase
                      << " ctrl=0x" << std::hex << control(in)
                      << " rtl=0x" << std::hex << actual << " expected=0x" << expected << '\n';
            throw std::runtime_error("pc_unit output mismatch");
        };
        const bool redirect = in.flow == Flow::jal || in.flow == Flow::jalr ||
                              (in.flow == Flow::branch && in.taken);
        check("pc_o", rtl.pc_o, pc);
        check("pc4_o", rtl.pc4_o, pc + 4u);
        check("halted_o", rtl.halted_o, halted);
        check("misaligned_o", rtl.misaligned_o, redirect && following_pc(pc, in) % 4 != 0);
    };
    const auto drive = [&](const Inputs& in) {
        rtl.rst_n = !in.reset;
        rtl.core_hold_i = in.hold;
        rtl.halt_i = in.halt;
        rtl.ctrl_i = control(in);
        rtl.br_taken_i = in.taken;
        rtl.imm_i = in.immediate;
        rtl.alu_res_i = in.alu_result;
        rtl.eval();
    };
    const auto cycle = [&](const Inputs& in) {
        drive(in);
        if (step != 0) verify(in, "before rising edge");

        rtl.clk = 1;
        rtl.eval();
        if (in.reset || in.hold) {
            pc = 0;
            halted = false;
        } else if (!halted) {
            if (in.halt) halted = true;
            else pc = following_pc(pc, in);
        }
        verify(in, "after rising edge");

        // A new instruction can change the control and halt request while
        // the clock is high. Neither registered output may move then.
        Inputs late = in;
        late.flow = Flow::sequential;
        late.sequential = load_half_unsigned;
        late.alu_result = 1;
        late.halt = true;
        drive(late);
        verify(late, "halt asserted while high");
        late.flow = Flow::jal;
        late.immediate = 12;
        late.halt = false;
        drive(late);
        verify(late, "halt released while high");

        rtl.clk = 0;
        rtl.eval();
        verify(late, "after falling edge");
        ++step;
    };

    rtl.clk = 0;
    Inputs reset;
    reset.reset = true;
    cycle(reset);
    for (word ctrl : sequential_ctrl) {
        Inputs sequential;
        sequential.sequential = ctrl;
        sequential.immediate = 0x22; // a false redirect would raise misaligned_o
        cycle(sequential);
    }
    cycle(reset);
    cycle({});
    cycle({Flow::jal, 0xfffffff8u}); // back across zero, then sequential wrap
    cycle({});
    cycle({Flow::jalr, 0, 0x101}); // bit 0 clears, bit 1 is preserved
    constexpr std::array<word, 6> branch_ops{0, 1, 4, 5, 6, 7};
    for (word op : branch_ops) {
        cycle({Flow::branch, 2, 0, op, false});
        cycle({Flow::branch, 0xfffffff8u, 0, op, true});
    }

    Inputs misaligned{Flow::jalr, 0, 0x103};
    misaligned.halt = true;
    cycle(misaligned); // flag the target, then retain PC when the core requests halt
    cycle({});
    cycle({Flow::jal, 8});
    Inputs hold;
    hold.hold = true;
    hold.halt = true; // hold clears halt and wins over a new halt request
    cycle(hold);
    cycle({});
    Inputs branch_fault{Flow::branch, 2, 0, 0, true};
    branch_fault.halt = true;
    cycle(branch_fault);
    cycle(reset); // reset also clears halt and an advanced PC
    cycle({});
    Inputs jal_fault{Flow::jal, 2};
    jal_fault.halt = true;
    cycle(jal_fault);
    cycle(reset);
    for (word ctrl : {illegal, halt_req}) {
        cycle({});
        Inputs stop;
        stop.sequential = ctrl;
        stop.halt = true;
        cycle(stop);
        cycle({});
        cycle(reset);
    }

    for (word ctrl : {load_half_unsigned, store_word}) {
        cycle({});
        Inputs access;
        access.sequential = ctrl;
        access.alu_result = ctrl == load_half_unsigned ? 1u : 2u;
        access.halt = misaligned_access(access);
        cycle(access);
        cycle({});
        cycle(reset);
    }

    std::mt19937 rng(0x0b100000u + seed);
    constexpr std::array<Flow, 4> flows{Flow::sequential, Flow::jal, Flow::jalr, Flow::branch};
    for (int n = 0; n < random_steps; ++n) {
        const word flags = rng();
        Inputs in;
        in.flow = flows[flags % flows.size()];
        in.immediate = rng() & 0xfffffffcu;
        in.alu_result = rng();
        in.branch_op = branch_ops[(flags >> 2) % branch_ops.size()];
        in.taken = (flags >> 5) & 1u;
        in.reset = ((flags >> 6) & 63u) == 0;
        in.hold = ((flags >> 12) & 31u) == 0;
        // Mostly aligned targets, with both aligned odd JALR addresses and bit-1 faults.
        if (in.flow == Flow::jalr && (flags & (1u << 17))) in.alu_result &= ~2u;
        if (((flags >> 18) & 15u) == 0) in.immediate |= 2u;
        in.sequential = sequential_ctrl[(flags >> 22) % sequential_ctrl.size()];
        if (((flags >> 22) & 31u) == 0) {
            in.flow = Flow::sequential;
            in.sequential = (flags & (1u << 27)) ? illegal : halt_req;
        }
        in.halt = (in.flow == Flow::sequential && (in.sequential & (illegal | halt_req))) ||
                  following_pc(pc, in) % 4 != 0 || misaligned_access(in);
        cycle(in);
    }
    rtl.final();
}
} // namespace

int main() {
    try {
        for (unsigned seed : {1u, 2u}) {
            VerilatedContext context;
            context.randReset(2);
            context.randSeed(seed);
            run(context, seed);
        }
    } catch (const std::runtime_error&) {
        return 1;
    }
    std::cout << "pc_unit: directed cases and " << 2 * random_steps << " random clock steps passed\n";
}
