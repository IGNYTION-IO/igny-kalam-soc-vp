// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : iss.cpp
// Created     : 2026-11-13
// Description : RV32I instruction-set core implementation.
// =============================================================================
#include <kalam/cpu/iss.hpp>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace kalam::cpu {
namespace {
std::uint32_t extend(std::uint32_t value, unsigned bits) {
    const auto sign = std::uint32_t{1} << (bits-1);
    return (value ^ sign) - sign;
}
bool signed_less(std::uint32_t a, std::uint32_t b) { return (a ^ 0x80000000u) < (b ^ 0x80000000u); }
std::uint32_t arithmetic_right(std::uint32_t value, unsigned amount) {
    amount &= 31;
    if (!amount) return value;
    return (value >> amount) | ((value & 0x80000000u) ? (UINT32_MAX << (32-amount)) : 0);
}
}

void iss::reset() { state_ = {}; state_.initialized = true; ++generation_; }
void issue::check_shadow(std::uint64_t cycle) const {
    if (!difference_) return;
    const auto& diff = *difference_;
    std::ostringstream detail;
    detail << "SHADOW_MISMATCH " << diff.port << " rtl=0x" << std::hex << diff.rtl
           << " model=0x" << diff.model << " at cycle " << std::dec << cycle
           << ", pc=0x" << std::hex << std::setfill('0') << std::setw(8) << pc_;
    throw std::runtime_error(detail.str());
}
void iss::validate(const issue& p) const {
    if (p.owner_ != this || p.generation_ != generation_ || p.pc_ != state_.pc)
        throw std::logic_error("stale, consumed or foreign CPU issue");
}
issue iss::prepare(std::uint32_t instruction, control ctrl) const {
    issue p;
    p.owner_ = this; p.generation_ = generation_; p.instruction_ = instruction;
    p.control_ = ctrl; p.pc_ = state_.pc;
    if (!ctrl.reset_n || ctrl.boot_hold) return p; // KSB-04, including first asserted cycle.
    if (!state_.initialized) throw std::logic_error("CPU requires a reset before execution");
    if (state_.halted) return p;
    p.idle_ = false;
    p.next_pc_ = state_.pc + 4;
    const unsigned opcode = instruction & 127, rd = (instruction >> 7) & 31;
    const unsigned f3 = (instruction >> 12) & 7, f7 = instruction >> 25;
    const auto a = state_.x[(instruction >> 15) & 31];
    const auto b = state_.x[(instruction >> 20) & 31];
    const auto immediate = extend(instruction >> 20, 12);
    bool adder_used = false;
    auto sum = [&](std::uint32_t lhs, std::uint32_t rhs, bool sub = false) {
        adder_used = true;
        const auto model = sub ? lhs - rhs : lhs + rhs;
        if (!adder_) return model;
        const auto rtl = adder_->sum(lhs, rhs, sub);
        if (shadow_adder_ && rtl != model)
            p.difference_ = issue::difference{"alu_adder.sum_o", rtl, model};
        return rtl;
    };
    bool branch = false;
    auto halt = [&](halt_reason why) {
        p.halt_ = why; p.next_pc_ = p.pc_; p.rd_ = 0; p.memory_ = {};
    };
    auto target = [&](std::uint32_t address) {
        if (address & 3) halt(halt_reason::misaligned_target);
        else p.next_pc_ = address;
    };
    switch (opcode) {
    case 0x37: // LUI
        p.rd_ = rd; p.value_ = sum(0, instruction & 0xfffff000u); break;
    case 0x17: // AUIPC
        p.rd_ = rd; p.value_ = sum(p.pc_, instruction & 0xfffff000u); break;
    case 0x6f: { // JAL
        const auto imm = extend(((instruction >> 31) << 20) | (((instruction >> 12) & 255) << 12) |
            (((instruction >> 20) & 1) << 11) | (((instruction >> 21) & 1023) << 1), 21);
        p.rd_ = rd; p.value_ = p.pc_ + 4; target(p.pc_ + imm); break;
    }
    case 0x67: // JALR (source operands sampled before any rd write)
        if (f3 != 0) { halt(halt_reason::illegal); break; }
        p.rd_ = rd; p.value_ = p.pc_ + 4; target(sum(a, immediate) & ~std::uint32_t{1}); break;
    case 0x63: // Conditional branches; untaken targets need not align.
        if (f3 == 2 || f3 == 3) halt(halt_reason::illegal);
        else branch = true;
        break;
    case 0x03: { // Loads: adapter supplies the complete aligned KSB word.
        unsigned width = 0;
        switch (f3) {
        case 0: case 4: width = 1; break;
        case 1: case 5: width = 2; break;
        case 2: width = 4; break;
        default: halt(halt_reason::illegal); break;
        }
        if (!width) break;
        const auto address = sum(a, immediate);
        if (address & (width-1)) { halt(halt_reason::misaligned_load); break; }
        p.rd_ = rd; p.load_signed_ = f3 == 0 || f3 == 1;
        p.memory_ = {memory_op::load, address, 0, width,
                     std::uint8_t(((1u << width)-1) << (address & 3))};
        break;
    }
    case 0x23: { // Stores place only the enabled bytes on the bus lanes.
        if (f3 > 2) { halt(halt_reason::illegal); break; }
        const unsigned width = 1u << f3;
        const auto imm = extend(((instruction >> 25) << 5) | ((instruction >> 7) & 31),12);
        const auto address = sum(a, imm);
        if (address & (width-1)) { halt(halt_reason::misaligned_store); break; }
        const auto data = width == 4 ? b : (b & ((1u << (width*8))-1)) << ((address & 3)*8);
        p.memory_ = {memory_op::store, address, data, width,
                     std::uint8_t(((1u << width)-1) << (address & 3))};
        break;
    }
    case 0x13: // Register-immediate.
        p.rd_ = rd;
        switch (f3) {
        case 0: p.value_ = sum(a, immediate); break;
        case 2: p.value_ = signed_less(a,immediate); break;
        case 3: p.value_ = a < immediate; break;
        case 4: p.value_ = a ^ immediate; break;
        case 6: p.value_ = a | immediate; break;
        case 7: p.value_ = a & immediate; break;
        case 1:
            if (f7) halt(halt_reason::illegal);
            else p.value_ = a << ((instruction >> 20) & 31);
            break;
        case 5:
            if (f7 == 0) p.value_ = a >> ((instruction >> 20) & 31);
            else if (f7 == 32) p.value_ = arithmetic_right(a,(instruction >> 20) & 31);
            else halt(halt_reason::illegal);
            break;
        }
        break;
    case 0x33: // Register-register; only SUB/SRA use funct7=0x20.
        p.rd_ = rd;
        if (f7 == 32 && f3 == 0) p.value_ = sum(a, b, true);
        else if (f7 == 32 && f3 == 5) p.value_ = arithmetic_right(a,b);
        else if (f7 != 0) halt(halt_reason::illegal);
        else switch (f3) {
        case 0: p.value_ = sum(a, b); break;
        case 1: p.value_ = a << (b & 31); break;
        case 2: p.value_ = signed_less(a,b); break;
        case 3: p.value_ = a < b; break;
        case 4: p.value_ = a ^ b; break;
        case 5: p.value_ = a >> (b & 31); break;
        case 6: p.value_ = a | b; break;
        case 7: p.value_ = a & b; break;
        }
        break;
    case 0x0f: // CORE-08: all other FENCE fields are ignored.
        if (f3 != 0) halt(halt_reason::illegal);
        break;
    case 0x73:
        halt(instruction == 0x00000073 ? halt_reason::ecall :
             instruction == 0x00100073 ? halt_reason::ebreak : halt_reason::illegal);
        break;
    default: halt(halt_reason::illegal); break;
    }
    // Other decoder classes default to ADD with rs1 and rs2. A legal
    // non-add register operation bypasses the adder entirely.
    const bool other_alu = (opcode == 0x13 || opcode == 0x33) &&
                           p.halt_ == halt_reason::none && f3 != 0;
    if (adder_ && !adder_used && !other_alu) sum(a, b);
    if (branch || comparator_) {
        const unsigned op = branch ? f3 : 0;
        bool model = false;
        switch (op) {
        case 0: model = a == b; break;
        case 1: model = a != b; break;
        case 4: model = signed_less(a,b); break;
        case 5: model = !signed_less(a,b); break;
        case 6: model = a < b; break;
        case 7: model = a >= b; break;
        }
        const bool taken = comparator_ ? comparator_->taken(a, b, op) : model;
        if (shadow_comparator_ && taken != model && !p.difference_)
            p.difference_ = issue::difference{"br_cmp.taken_o", taken, model};
        if (branch && taken) {
            const auto imm = extend(((instruction >> 31) << 12) | (((instruction >> 7) & 1) << 11) |
                (((instruction >> 25) & 63) << 5) | (((instruction >> 8) & 15) << 1), 13);
            target(p.pc_ + imm);
        }
    }
    return p;
}
retirement iss::resolve(const issue& p, std::optional<std::uint32_t> read_word) const {
    validate(p);
    retirement r; r.issue_ = p; r.value_ = p.value_;
    if (p.memory_.operation == memory_op::load) {
        if (!read_word) throw std::logic_error("load requires a valid aligned KSB read word");
        const auto shifted = *read_word >> ((p.memory_.address & 3)*8);
        if (p.memory_.width == 4) r.value_ = shifted;
        else {
            const auto bits = p.memory_.width*8;
            const auto value = shifted & ((1u << bits)-1);
            r.value_ = p.load_signed_ ? extend(value,bits) : value;
        }
    } else if (read_word) throw std::logic_error("unexpected read word for a non-load issue");
    return r;
}
void iss::debug_replace(const std::array<std::uint32_t, 32>& x, std::uint32_t pc) {
    state_.x = x;
    state_.pc = pc;
}
edge_result iss::commit(const retirement& r) {
    const auto& p = r.issue_;
    validate(p);
    edge_result edge;
    edge.pc_before = state_.pc;
    edge.clock_eligible = r.clock_eligible();
    if (!p.control_.reset_n || p.control_.boot_hold) reset();
    else {
        if (p.halt_ != halt_reason::none) {
            state_.halted = true; state_.cause = p.halt_;
        } else if (!p.idle_) {
            edge.retired = true;
            edge.rd = p.rd_; edge.value = r.value_;
            edge.register_write = p.rd_ != 0;
            if (edge.register_write) state_.x[p.rd_] = r.value_;
            state_.pc = p.next_pc_;
        }
        ++generation_;
    }
    edge.pc_after = state_.pc;
    edge.halted = state_.halted; edge.cause = state_.cause;
    return edge;
}
}
