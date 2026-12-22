// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : gpio_core.cpp
// Created     : 2026-11-14
// Description : GPIO functional core.
// =============================================================================
// GPIO functional core. Spec v1.2.1: GPIO register table (section 7), GPIO-01, GPIO-02, TOP-03,
// RST-01, RST-03 and the section 3 access rules.
#include <kalam/ip/gpio/gpio_core.hpp>
#include <kalam/regs/generated/ids.hpp>

#include <cstring>
#include <stdexcept>

namespace kalam::ip::gpio {

namespace ids = kalam::regs::gpio;

core::core(const regs::bank_desc& desc) : bank_(desc, *this), mask_(0) {
    if (std::strcmp(desc.ip, "gpio") != 0) throw std::invalid_argument("not a GPIO bank");
    if (desc.count != 6) throw std::invalid_argument("GPIO bank must have six registers");
    mask_ = desc.registers[ids::OUT].writable_mask;
    if (mask_ == 0 || desc.registers[ids::OE].writable_mask != mask_ ||
        desc.registers[ids::IN].computed_mask != mask_)
        throw std::invalid_argument("GPIO pin width differs between OUT, OE and IN");
}

regs::read_result core::computed_value(regs::reg_id id) const {
    if (id != ids::IN) return {regs::status::contract, 0, false, nullptr};
    if (!valid_) return {regs::status::blocked, 0, false, "unready_or_unknown_reset"};
    return {regs::status::ok, sync2_, true, nullptr}; // IN = second synchroniser stage
}

regs::read_receipt core::make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const {
    throw std::logic_error("GPIO registers have no read side effect");
}

regs::status core::admit_write(const regs::write_plan&) const { return regs::status::ok; }

std::uint32_t core::gpio_o() const {
    const auto r = bank_.peek(ids::OUT);
    return r.value_valid ? r.value : 0;
}

std::uint32_t core::gpio_oe() const {
    const auto r = bank_.peek(ids::OE);
    return r.value_valid ? r.value : 0;
}

void core::power_on(output_sink& sink) {
    if (outputs_published_) return;
    // The values the reset state implies (contract R2): OUT and OE reset values.
    const auto& r = bank_.describe().registers;
    last_out_ = r[ids::OUT].reset_value & r[ids::OUT].stored_mask;
    last_oe_ = r[ids::OE].reset_value & r[ids::OE].stored_mask;
    outputs_published_ = true;
    sink.emit(out_port_gpio_o, last_out_);
    sink.emit(out_port_gpio_oe, last_oe_);
}

void core::publish_outputs(output_sink& sink) {
    const auto o = gpio_o(), e = gpio_oe();
    if (!outputs_published_ || o != last_out_) sink.emit(out_port_gpio_o, o);
    if (!outputs_published_ || e != last_oe_) sink.emit(out_port_gpio_oe, e);
    last_out_ = o;
    last_oe_ = e;
    outputs_published_ = true;
}

void core::step(const edge_input& in, output_sink& sink) {
    if (in.input_count != 1) throw std::logic_error("GPIO has one input port");
    if (!in.ctrl.rst_n) {
        // RST-01/RST-03: every register at its reset value; GPIO-02: both synchroniser flops 0.
        bank_.reset();
        sync1_ = sync2_ = 0;
        valid_ = true;
        publish_outputs(sink);
        return;
    }
    if (!valid_) return; // before the first reset edge nothing is chip behaviour

    // Every term below is computed from the state before this edge.
    const std::uint32_t raw = in.inputs[0] & mask_;
    const std::uint32_t next_sync1 = raw, next_sync2 = sync1_;

    if (const auto* p = in.plan) {
        const auto& r = bank_.describe().registers[p->id];
        const std::uint32_t bits = p->wdata & mask_;
        const std::uint32_t out = gpio_o();
        switch (r.on_write) {
        case regs::write_effect::assign_gpio_out:
        case regs::write_effect::assign_gpio_oe:
            bank_.apply(*p);
            break;
        case regs::write_effect::set_gpio_out_bits:
            bank_.apply_hw(ids::OUT, out | bits, mask_);
            break;
        case regs::write_effect::clear_gpio_out_bits:
            bank_.apply_hw(ids::OUT, out & ~bits, mask_);
            break;
        case regs::write_effect::toggle_gpio_out_bits:
            bank_.apply_hw(ids::OUT, out ^ bits, mask_);
            break;
        case regs::write_effect::ignore_without_read_effect:
            break; // RO IN: the write is ignored with no side effect (section 3)
        default:
            throw std::logic_error("unexpected GPIO write effect");
        }
    }
    if (in.receipt) throw std::logic_error("GPIO has no read receipts");

    sync1_ = next_sync1;
    sync2_ = next_sync2;
    publish_outputs(sink);
}

void core::advance_idle(std::uint64_t n, const ctrl_state& ctrl, const std::uint32_t* inputs) {
    if (!ctrl.rst_n) throw std::logic_error("advance_idle is for running edges only");
    if (!valid_ || n == 0) return;
    const std::uint32_t raw = inputs[0] & mask_;
    if (n == 1) {
        sync2_ = sync1_;
        sync1_ = raw;
    } else {
        sync2_ = raw;
        sync1_ = raw;
    }
}

} // namespace kalam::ip::gpio
