// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : lsu.cpp
// Created     : 2026-12-15
// Description : Port checks for KSB access, subword loads and alignment.
// =============================================================================
#include "V_kalam_lsu.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using word = std::uint32_t;

// Complete ctrl_t words for the B3 instructions that feed this B8 block.
constexpr word src_b_imm = 1u << 22;
constexpr word load = (1u << 25) | src_b_imm | (1u << 13) | (1u << 12);
constexpr word store = src_b_imm | (1u << 15) | (1u << 11);
constexpr word load_unsigned = 1u << 8;
constexpr word half = 1u << 9;
constexpr word full = 2u << 9;
constexpr word halt_flags = 3u;

enum class Access { none, read, write };
struct Operation {
    const char* name;
    Access access;
    unsigned bytes;
    bool sign_extend;
    word control;
};
constexpr std::array<Operation, 11> operations{{
    {"LB", Access::read, 1, true, load},
    {"LBU", Access::read, 1, false, load | load_unsigned},
    {"LH", Access::read, 2, true, load | half},
    {"LHU", Access::read, 2, false, load | half | load_unsigned},
    {"LW", Access::read, 4, false, load | full},
    {"SB", Access::write, 1, false, store},
    {"SH", Access::write, 2, false, store | half},
    {"SW", Access::write, 4, false, store | full},
    {"ADD", Access::none, 1, false, 1u << 25},
    {"illegal", Access::none, 1, false, 1u << 1},
    {"ECALL", Access::none, 1, false, 1u},
}};

word byte_at(word value, unsigned lane) {
    return (value >> (8u * lane)) & 0xffu;
}

// CORE-07 and KSB-01 define the byte placement. Build it from individual
// addressed bytes so a shared shift or mask error cannot hide in the oracle.
void check(V_kalam_lsu& rtl, const Operation& op, bool active, word address,
           word store_data, word bus_data) {
    rtl.ctrl_i = op.control;
    rtl.addr_i = address;
    rtl.store_data_i = store_data;
    rtl.ksb_rdata = bus_data;
    rtl.active_i = active;
    rtl.eval();

    const auto verify = [&](const char* port, word actual, word expected) {
        if (actual == expected) return;
        std::cerr << "lsu." << port << " " << op.name << " active=" << active << std::hex
                  << " addr=0x" << address << " store=0x" << store_data << " bus=0x" << bus_data
                  << " rtl=0x" << actual << " expected=0x" << expected << '\n';
        throw std::runtime_error("lsu output mismatch");
    };
    const bool misaligned = op.access != Access::none && address % op.bytes != 0;
    const bool cycle = active && !misaligned;
    const bool read = cycle && op.access == Access::read;
    const bool write = cycle && op.access == Access::write;
    verify("misaligned_o", rtl.misaligned_o, misaligned);
    verify("ksb_re", rtl.ksb_re, read);
    verify("ksb_we", rtl.ksb_we, write);
    if (!read && !write) return; // Payload is meaningful only on a request.

    const unsigned lane = address % 4;
    verify("ksb_addr", rtl.ksb_addr, address - lane);
    if (write) {
        word data = 0;
        word enables = 0;
        word mask = 0;
        for (unsigned i = 0; i < op.bytes; ++i) {
            const unsigned bus_lane = lane + i;
            enables |= 1u << bus_lane;
            mask |= 0xffu << (8u * bus_lane);
            data |= byte_at(store_data, i) << (8u * bus_lane);
        }
        verify("ksb_be", rtl.ksb_be, enables);
        verify("ksb_wdata", rtl.ksb_wdata & mask, data);
    } else {
        word data = 0;
        for (unsigned i = 0; i < op.bytes; ++i)
            data |= byte_at(bus_data, lane + i) << (8u * i);
        const bool negative = (byte_at(bus_data, lane + op.bytes - 1) & 0x80u) != 0;
        if (op.sign_extend && negative) data |= 0xffffffffu << (8u * op.bytes);
        verify("load_data_o", rtl.load_data_o, data);
    }
}
} // namespace

int main() {
    V_kalam_lsu rtl;
    try {
        constexpr std::array<word, 4> aligned_bases{0, 0x10000000u, 0x20000000u, 0xfffffffcu};
        constexpr std::array<word, 6> data{0, 0xffffffffu, 0x00808000u, 0x807fff01u,
                                          0x7f8001ffu, 0x12345678u};
        for (const auto& op : operations) {
            for (word base : aligned_bases) {
                for (unsigned lane = 0; lane < 4; ++lane) {
                    for (word value : data) {
                        if ((op.control & halt_flags) == 0)
                            check(rtl, op, true, base + lane, ~value, value);
                        check(rtl, op, false, base + lane, ~value, value);
                    }
                }
            }
        }

        constexpr int random_vectors = 1'000'000;
        std::mt19937 rng(0x000b8008u);
        for (int n = 0; n < random_vectors; ++n) {
            const auto& op = operations[rng() % operations.size()];
            const bool active = rng() % 2u != 0 && (op.control & halt_flags) == 0;
            const word address = rng();
            const word store_data = rng();
            const word bus_data = rng();
            check(rtl, op, active, address, store_data, bus_data);
        }
        std::cout << "lsu: directed size, sign, lane and alignment cases and "
                  << random_vectors << " random vectors passed\n";
    } catch (const std::runtime_error&) {
        return 1;
    }
    rtl.final();
}
