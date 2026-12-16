// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : regfile.cpp
// Created     : 2026-12-15
// Description : Port-level checks for the clocked register file.
// =============================================================================
#include "V_kalam_regfile.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using word = std::uint32_t;
constexpr int random_steps = 1'000'000;

void run(VerilatedContext& context, unsigned seed) {
    V_kalam_regfile rtl{&context};
    std::array<word, 32> registers{};
    unsigned step = 0;
    const auto verify = [&](const char* phase) {
        const auto check = [&](const char* port, unsigned address, word actual) {
            if (actual == registers[address]) return;
            std::cerr << "regfile." << port << " step=" << step << " phase=" << phase
                      << " x" << address << " rtl=0x" << std::hex << actual
                      << " expected=0x" << registers[address] << '\n';
            throw std::runtime_error("regfile output mismatch");
        };
        check("rs1_data_o", rtl.rs1_i, rtl.rs1_data_o);
        check("rs2_data_o", rtl.rs2_i, rtl.rs2_data_o);
    };
    const auto cycle = [&](unsigned rs1, unsigned rs2, bool write, unsigned rd, word value,
                           bool reset = false) {
        rtl.rst_n = !reset;
        rtl.rs1_i = rs1;
        rtl.rs2_i = rs2;
        rtl.we_i = write;
        rtl.rd_i = rd;
        rtl.rd_data_i = value;
        rtl.eval();
        if (step != 0) verify("before rising edge");

        rtl.clk = 1;
        rtl.eval();
        if (reset) registers.fill(0);
        else if (write && rd != 0) registers[rd] = value;
        verify("after rising edge");

        // Change addresses while high to check that both read ports are combinational.
        rtl.rs1_i = rs2;
        rtl.rs2_i = rs1;
        rtl.eval();
        verify("while high");

        // A new write request while the clock is high must wait for a rising edge.
        const unsigned late_rd = rd == 31 ? 30 : 31;
        rtl.we_i = 0;
        rtl.rd_i = late_rd;
        rtl.rd_data_i = ~registers[late_rd];
        rtl.rs1_i = late_rd;
        rtl.rs2_i = rd;
        rtl.eval();
        verify("write disabled while high");
        rtl.we_i = 1;
        rtl.eval();
        verify("write enabled while high");
        rtl.clk = 0;
        rtl.eval();
        verify("after falling edge");
        ++step;
    };

    rtl.clk = 0;
    cycle(1, 31, false, 0, 0, true);
    for (unsigned r = 0; r < registers.size(); ++r) {
        cycle(r, r, true, r, 0x80000000u + r); // old value before edge, new value after
        cycle(r, r, false, r, 0xffffffffu);
    }
    for (unsigned r = 0; r < registers.size(); ++r) cycle(r, 31 - r, false, 0, 0);
    cycle(31, 1, true, 31, 0xa5a5a5a5u, true); // reset wins over write
    for (unsigned r = 0; r < registers.size(); ++r) cycle(r, 31 - r, false, 0, 0);

    std::mt19937 rng(0x0b500000u + seed);
    for (int n = 0; n < random_steps; ++n) {
        const word selection = rng();
        const unsigned rd = selection & 31u;
        const unsigned rs1 = (selection & (1u << 15)) ? rd : (selection >> 5) & 31u;
        const unsigned rs2 = (selection & (1u << 16)) ? rd : (selection >> 10) & 31u;
        const bool write = (selection >> 17) & 1u;
        const bool reset = (selection >> 24) == 0;
        cycle(rs1, rs2, write, rd, rng(), reset);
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
    std::cout << "regfile: directed cases and " << 2 * random_steps << " random clock steps passed\n";
}
