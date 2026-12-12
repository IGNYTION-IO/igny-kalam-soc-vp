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
enum class imm_type : std::uint32_t { i, s, b, u, j };
enum class alu_op : std::uint32_t { add, sub, sll, slt, sltu, xor_, srl, sra, or_, and_ };
enum class operands { registers, reg_imm, pc_imm, zero_imm };
struct datapath {
    bool legal;
    imm_type type = imm_type::i;
    operands inputs = operands::registers;
    alu_op op = alu_op::add;
};

datapath decode(std::uint32_t instruction, unsigned opcode, unsigned f3, unsigned f7) {
    constexpr alu_op operations[] = {alu_op::add, alu_op::sll, alu_op::slt, alu_op::sltu,
                                     alu_op::xor_, alu_op::srl, alu_op::or_, alu_op::and_};
    switch (opcode) {
    case 0x37: return {true, imm_type::u, operands::zero_imm};
    case 0x17: return {true, imm_type::u, operands::pc_imm};
    case 0x6f: return {true, imm_type::j};
    case 0x67: if (f3 == 0) return {true, imm_type::i, operands::reg_imm}; break;
    case 0x63: if (f3 != 2 && f3 != 3) return {true, imm_type::b}; break;
    case 0x03: if (f3 != 3 && f3 <= 5) return {true, imm_type::i, operands::reg_imm}; break;
    case 0x23: if (f3 <= 2) return {true, imm_type::s, operands::reg_imm}; break;
    case 0x13:
        if (f3 == 5 && f7 == 32) return {true, imm_type::i, operands::reg_imm, alu_op::sra};
        if ((f3 != 1 && f3 != 5) || f7 == 0)
            return {true, imm_type::i, operands::reg_imm, operations[f3]};
        break;
    case 0x33:
        if (f7 == 32 && f3 == 0) return {true, imm_type::i, operands::registers, alu_op::sub};
        if (f7 == 32 && f3 == 5) return {true, imm_type::i, operands::registers, alu_op::sra};
        if (f7 == 0) return {true, imm_type::i, operands::registers, operations[f3]};
        break;
    case 0x0f: if (f3 == 0) return {true}; break;
    case 0x73: if (instruction == 0x73 || instruction == 0x00100073) return {true}; break;
    }
    return {false};
}

std::uint32_t immediate_for(std::uint32_t instruction, imm_type type) {
    switch (type) {
    case imm_type::i: return extend(instruction >> 20, 12);
    case imm_type::s: return extend(((instruction >> 25) << 5) | ((instruction >> 7) & 31), 12);
    case imm_type::b: return extend(((instruction >> 31) << 12) | (((instruction >> 7) & 1) << 11) |
        (((instruction >> 25) & 63) << 5) | (((instruction >> 8) & 15) << 1), 13);
    case imm_type::u: return instruction & 0xfffff000u;
    case imm_type::j: return extend(((instruction >> 31) << 20) | (((instruction >> 12) & 255) << 12) |
        (((instruction >> 20) & 1) << 11) | (((instruction >> 21) & 1023) << 1), 21);
    }
    throw std::logic_error("unknown CPU immediate type");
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
    const auto decoded = decode(instruction, opcode, f3, f7);
    auto compare = [&](const char* port, std::uint32_t rtl, std::uint32_t model) {
        if (!p.difference_ && rtl != model) p.difference_ = issue::difference{port, rtl, model};
    };

    auto immediate = immediate_for(instruction, decoded.type);
    if (imm_gen_) {
        const auto rtl = imm_gen_->imm(instruction, static_cast<std::uint32_t>(decoded.type));
        if (shadow_imm_gen_) compare("imm_gen.imm_o", rtl, immediate);
        immediate = rtl;
    }
    const auto lhs = decoded.inputs == operands::pc_imm ? p.pc_ :
                     decoded.inputs == operands::zero_imm ? 0u : a;
    const auto rhs = decoded.inputs == operands::registers ? b : immediate;
    const auto model_alu = [&] {
        switch (decoded.op) {
        case alu_op::add:
        case alu_op::sub: {
            const bool sub = decoded.op == alu_op::sub;
            const auto model = sub ? lhs - rhs : lhs + rhs;
            if (!adder_) return model;
            const auto rtl = adder_->sum(lhs, rhs, sub);
            if (shadow_adder_) compare("alu_adder.sum_o", rtl, model);
            return rtl;
        }
        case alu_op::sll: return lhs << (rhs & 31);
        case alu_op::slt: return std::uint32_t(signed_less(lhs, rhs));
        case alu_op::sltu: return std::uint32_t(lhs < rhs);
        case alu_op::xor_: return lhs ^ rhs;
        case alu_op::srl: return lhs >> (rhs & 31);
        case alu_op::sra: return arithmetic_right(lhs, rhs);
        case alu_op::or_: return lhs | rhs;
        case alu_op::and_: return lhs & rhs;
        }
        throw std::logic_error("unknown CPU ALU operation");
    };
    auto value = alu_ && !shadow_alu_ ? 0u : model_alu();
    if (alu_) {
        const auto rtl = alu_->res(lhs, rhs, static_cast<std::uint32_t>(decoded.op));
        if (shadow_alu_) compare("alu.res_o", rtl, value);
        value = rtl;
    }

    const bool branch = decoded.legal && opcode == 0x63;
    const unsigned op = branch ? f3 : 0;
    bool model_taken = false;
    switch (op) {
    case 0: model_taken = a == b; break;
    case 1: model_taken = a != b; break;
    case 4: model_taken = signed_less(a,b); break;
    case 5: model_taken = !signed_less(a,b); break;
    case 6: model_taken = a < b; break;
    case 7: model_taken = a >= b; break;
    }
    const bool taken = comparator_ ? comparator_->taken(a, b, op) : model_taken;
    if (shadow_comparator_) compare("br_cmp.taken_o", taken, model_taken);

    auto halt = [&](halt_reason why) {
        p.halt_ = why; p.next_pc_ = p.pc_; p.rd_ = 0; p.memory_ = {};
    };
    auto target = [&](std::uint32_t address) {
        if (address & 3) halt(halt_reason::misaligned_target);
        else p.next_pc_ = address;
    };
    if (!decoded.legal) {
        halt(halt_reason::illegal);
        return p;
    }

    switch (opcode) {
    case 0x37: // LUI
    case 0x17: // AUIPC
    case 0x13: // Register-immediate
    case 0x33: // Register-register
        p.rd_ = rd; p.value_ = value; break;
    case 0x6f: // JAL
        p.rd_ = rd; p.value_ = p.pc_ + 4; target(p.pc_ + immediate); break;
    case 0x67: // JALR
        p.rd_ = rd; p.value_ = p.pc_ + 4; target(value & ~std::uint32_t{1}); break;
    case 0x63:
        if (taken) target(p.pc_ + immediate);
        break;
    case 0x03: { // Loads: adapter supplies the complete aligned KSB word.
        const unsigned width = 1u << (f3 & 3);
        const auto address = value;
        if (address & (width-1)) { halt(halt_reason::misaligned_load); break; }
        p.rd_ = rd; p.load_signed_ = f3 == 0 || f3 == 1;
        p.memory_ = {memory_op::load, address, 0, width,
                     std::uint8_t(((1u << width)-1) << (address & 3))};
        break;
    }
    case 0x23: { // Stores place only the enabled bytes on the bus lanes.
        const unsigned width = 1u << f3;
        const auto address = value;
        if (address & (width-1)) { halt(halt_reason::misaligned_store); break; }
        const auto data = width == 4 ? b : (b & ((1u << (width*8))-1)) << ((address & 3)*8);
        p.memory_ = {memory_op::store, address, data, width,
                     std::uint8_t(((1u << width)-1) << (address & 3))};
        break;
    }
    case 0x73: halt(instruction == 0x73 ? halt_reason::ecall : halt_reason::ebreak); break;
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
