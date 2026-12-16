// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : counters_core.cpp
// Created     : 2026-11-14
// Description : Counters functional core: 64-bit CYCLE and INSTRET.
// =============================================================================
// Counters functional core. Spec v1.2.1: counters register table (section 7), CNT-01..CNT-06,
// CORE-11, CORE-13, RST-01, RST-02 and the section 3 access rules.
#include <kalam/ip/counters/counters_core.hpp>
#include <kalam/regs/generated/ids.hpp>

#include <cstring>
#include <stdexcept>

namespace kalam::ip::counters {

namespace ids = kalam::regs::counters;

namespace {

void require(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

std::uint32_t low(std::uint64_t v) { return static_cast<std::uint32_t>(v); }
std::uint32_t high(std::uint64_t v) { return static_cast<std::uint32_t>(v >> 32); }

} // namespace

core::core(const regs::bank_desc& desc, cycle_source source) : bank_(desc, *this), source_(source) {
    require(std::strcmp(desc.ip, "counters") == 0, "not a counters bank");
    require(desc.count == 4, "counters bank must have four registers");
    const auto& r = desc.registers;
    const struct {
        regs::reg_id id;
        const char* name;
        regs::read_effect effect;
    } expected[] = {{ids::CYCLE_LO, "CYCLE_LO", regs::read_effect::latch_high},
                    {ids::CYCLE_HI, "CYCLE_HI", regs::read_effect::none},
                    {ids::INSTRET_LO, "INSTRET_LO", regs::read_effect::latch_high},
                    {ids::INSTRET_HI, "INSTRET_HI", regs::read_effect::none}};
    for (const auto& e : expected) {
        require(std::strcmp(r[e.id].name, e.name) == 0, "counters register order changed");
        require(r[e.id].mode == regs::access::ro && r[e.id].computed_mask == 0xffffffffu &&
                    r[e.id].on_read == e.effect,
                "counters register is not a read-only computed word with its read effect");
    }
    require(!r[ids::CYCLE_HI].conditional_question && !r[ids::INSTRET_HI].conditional_question,
            "counters bank must expose both latched high halves");
}

bool core::is_cycle_register(regs::reg_id id) const {
    return id == ids::CYCLE_LO || id == ids::CYCLE_HI;
}

regs::read_result core::computed_value(regs::reg_id id) const {
    if (!valid_) return {regs::status::blocked, 0, false, "unready_or_unknown_reset"};
    switch (id) {
    case ids::CYCLE_LO: return {regs::status::ok, low(cycle_.value), true, nullptr};
    case ids::CYCLE_HI: return {regs::status::ok, cycle_.high_latch, true, nullptr};
    case ids::INSTRET_LO: return {regs::status::ok, low(instret_.value), true, nullptr};
    case ids::INSTRET_HI: return {regs::status::ok, instret_.high_latch, true, nullptr};
    default: return {regs::status::contract, 0, false, nullptr};
    }
}

regs::read_receipt core::make_receipt(regs::reg_id id, std::uint64_t epoch,
                                      std::uint64_t edge) const {
    // CNT-06: the receipt carries the value from the start of the reading clock; its high half
    // is latched at the closing edge.
    if (id == ids::CYCLE_LO) return {id, epoch, edge, cycle_.value};
    if (id == ids::INSTRET_LO) return {id, epoch, edge, instret_.value};
    throw std::logic_error("only CYCLE_LO and INSTRET_LO have a read side effect");
}

regs::status core::admit_write(const regs::write_plan&) const {
    return regs::status::contract; // every counters register is RO; the bank never asks
}

void core::step(const edge_input& in, output_sink&) {
    if (in.input_count != 0) throw std::logic_error("the counters have no input port");
    if (!in.ctrl.rst_n) {
        // RST-01, CNT-04: both counters and both latched high halves are 0.
        bank_.reset();
        cycle_ = counter{};
        instret_ = counter{};
        valid_ = true;
        return;
    }
    if (!valid_) return; // before the first reset edge nothing is chip behaviour

    // Every term below is computed from the state before this edge.
    if (const auto* p = in.plan) {
        // Section 3: a write to an RO register is ignored and has no read side effect.
        if (bank_.describe().registers[p->id].on_write !=
            regs::write_effect::ignore_without_read_effect)
            throw std::logic_error("unexpected counters write effect");
    }
    counter next_cycle = cycle_, next_instret = instret_;
    if (const auto* r = in.receipt) {
        counter* latch = r->id == ids::CYCLE_LO     ? &next_cycle
                         : r->id == ids::INSTRET_LO ? &next_instret
                                                    : nullptr;
        if (!latch) throw std::logic_error("read receipt for a register without a read effect");
        latch->high_latch = high(r->snapshot); // CNT-06: the same snapshot the read returned
        latch->latched = true;
    }
    if (in.ctrl.boot_hold) {
        // CNT-05, RST-02: hold clears only the live counters. Preserve both high latches.
        next_cycle.value = 0;
        next_instret.value = 0;
    } else {
        // CNT-01 (halted clocks included, CORE-13); CNT-02, CORE-11: only retirements.
        if (source_ == cycle_source::every_clock || in.ctrl.retire) ++next_cycle.value;
        if (in.ctrl.retire) ++next_instret.value;
    }
    cycle_ = next_cycle;
    instret_ = next_instret;
}

void core::advance_idle(std::uint64_t n, const ctrl_state& ctrl, const std::uint32_t*) {
    if (!ctrl.rst_n) throw std::logic_error("advance_idle is for running edges only");
    if (!valid_ || n == 0) return;
    if (ctrl.boot_hold) {
        cycle_.value = 0;
        instret_.value = 0;
        return;
    }
    if (source_ == cycle_source::every_clock || ctrl.retire) cycle_.value += n;
    if (ctrl.retire) instret_.value += n;
}

} // namespace kalam::ip::counters
