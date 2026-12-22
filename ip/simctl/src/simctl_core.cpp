// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : simctl_core.cpp
// Created     : 2026-11-27
// Description : Simulation control functional core: PUTC and EXIT.
// =============================================================================
// Simulation control functional core. Spec v1.2.1: simulation control register table (section 7),
// SIM-01, CORE-13 and the section 3 access rules.
#include <kalam/ip/simctl/simctl_core.hpp>
#include <kalam/regs/generated/ids.hpp>

#include <cstring>
#include <stdexcept>

namespace kalam::ip::simctl {

namespace ids = kalam::regs::simctl;

core::core(const regs::bank_desc& desc) : bank_(desc, *this) {
    if (std::strcmp(desc.ip, "simctl") != 0) throw std::invalid_argument("not a simctl bank");
    if (desc.count != 2) throw std::invalid_argument("simctl bank must have two registers");
    const auto& putc = desc.registers[ids::PUTC];
    const auto& exit = desc.registers[ids::EXIT];
    if (putc.offset != 0x00 || putc.mode != regs::access::wo ||
        putc.on_write != regs::write_effect::emit_low_byte_in_simulation_ignore_in_silicon ||
        exit.offset != 0x04 || exit.mode != regs::access::wo ||
        exit.on_write != regs::write_effect::end_simulation_zero_pass_other_fail_ignore_in_silicon)
        throw std::invalid_argument("simctl bank differs from the section 7 table");
}

regs::read_result core::computed_value(regs::reg_id) const {
    return {regs::status::contract, 0, false, nullptr}; // no register has a computed field
}

regs::read_receipt core::make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const {
    throw std::logic_error("simctl registers have no read side effect");
}

regs::status core::admit_write(const regs::write_plan&) const { return regs::status::ok; }

void core::step(const edge_input& in, output_sink& sink) {
    if (in.input_count != 0) throw std::logic_error("simctl has no input port");
    if (!in.ctrl.rst_n) {
        // RST-01: the registers hold no storage, so reset only makes the core ready.
        bank_.reset();
        valid_ = true;
        return;
    }
    if (!valid_) return; // before the first reset edge nothing is chip behaviour
    if (in.receipt) throw std::logic_error("simctl has no read receipts");
    const auto* p = in.plan;
    if (!p) return;
    // SIM-01, CORE-13: the store's effect is reported at its own edge, the one that retires it.
    switch (bank_.describe().registers[p->id].on_write) {
    case regs::write_effect::emit_low_byte_in_simulation_ignore_in_silicon:
        sink.emit(out_port_putc, p->wdata & ids::PUTC_CHARACTER_MASK);
        break;
    case regs::write_effect::end_simulation_zero_pass_other_fail_ignore_in_silicon:
        sink.emit(out_port_exit, p->wdata & ids::EXIT_CODE_MASK);
        break;
    default:
        throw std::logic_error("unexpected simctl write effect");
    }
}

void core::advance_idle(std::uint64_t, const ctrl_state& ctrl, const std::uint32_t*) {
    if (!ctrl.rst_n) throw std::logic_error("advance_idle is for running edges only");
    // No state changes on an edge without a store.
}

} // namespace kalam::ip::simctl
