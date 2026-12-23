// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2cm_core.cpp
// Created     : 2026-11-27
// Description : I2C master functional core.
// =============================================================================
// I2C master functional core. Spec v1.2.1: I2C master table (section 9), I2CM-01 to I2CM-08,
// section 3 access rules, RST-01, RST-02, RST-03.
#include <kalam/ip/i2cm/i2cm_core.hpp>
#include <kalam/regs/generated/ids.hpp>

#include <cstring>
#include <stdexcept>

namespace kalam::ip::i2cm {

namespace ids = kalam::regs::i2cm;
using regs::access;
using regs::read_effect;
using regs::write_effect;

std::uint32_t command::pack() const {
    return std::uint32_t(op) | std::uint32_t(data) << 8 | std::uint32_t(nack) << 16;
}

command command::unpack(std::uint32_t v) {
    command c;
    c.op = operation(v & 0x7u);
    c.data = std::uint8_t((v >> 8) & 0xFFu);
    c.nack = (v >> 16) & 1u;
    return c;
}

std::uint32_t reply::pack() const {
    const std::uint32_t s = stretch > max_stretch ? max_stretch : stretch;
    return std::uint32_t(data) | std::uint32_t(ack) << 8 | s << 9;
}

reply reply::unpack(std::uint32_t v) {
    reply r;
    r.data = std::uint8_t(v & 0xFFu);
    r.ack = (v >> 8) & 1u;
    r.stretch = v >> 9;
    return r;
}

std::uint32_t command_periods(operation op) {
    // I2CM-07: START and STOP take 1 T; WRITE and READ 9 T (8 bits plus ACK or NACK).
    return op == operation::write || op == operation::read ? 9u : 1u;
}

std::uint64_t q1_wait_clocks(std::uint32_t presc, std::uint64_t held) {
    // I2CM-07: the third rising edge after SCL is high, against PRESC + 1 clocks.
    const std::uint64_t seen = held + sync_clocks + 1u, quarter = std::uint64_t(presc) + 1u;
    return seen > quarter ? seen - quarter : 0u;
}

std::uint32_t command_clocks(operation op, std::uint32_t presc, bool scl_high) {
    // I2CM-07: each bit is T = 4 x (PRESC + 1) clocks, plus the wait of each bit that raises SCL.
    const std::uint32_t bits = command_periods(op), waits = scl_high ? bits - 1u : bits;
    return bits * 4u * (presc + 1u) + waits * std::uint32_t(q1_wait_clocks(presc));
}

namespace {
bool is(const regs::reg_desc& r, std::uint32_t offset, access mode, write_effect w) {
    return r.offset == offset && r.mode == mode && r.on_write == w;
}
} // namespace

core::core(const regs::bank_desc& desc) : bank_(desc, *this) {
    if (std::strcmp(desc.ip, "i2c_master") != 0) throw std::invalid_argument("not an I2C master bank");
    if (desc.count != 6) throw std::invalid_argument("I2C master bank must have six registers");
    const regs::reg_desc* r = desc.registers;
    // The section 9 table, as the core implements it: anything else is another IP.
    if (!is(r[ids::CTRL], 0x00, access::rw, write_effect::assign_if_not_busy) ||
        r[ids::CTRL].writable_mask != ids::CTRL_EN_MASK ||
        !is(r[ids::PRESC], 0x04, access::rw, write_effect::assign_if_not_busy) ||
        r[ids::PRESC].writable_mask != ids::PRESC_PRESCALER_MASK ||
        !is(r[ids::CMD], 0x08, access::wo,
            write_effect::execute_legal_command_if_enabled_and_not_busy_otherwise_ignore) ||
        !is(r[ids::TXDATA], 0x0C, access::rw,
            write_effect::assign_even_while_busy_sample_at_write_command_start) ||
        r[ids::TXDATA].writable_mask != ids::TXDATA_DATA_MASK ||
        !is(r[ids::RXDATA], 0x10, access::ro, write_effect::ignore_without_read_effect) ||
        r[ids::RXDATA].stored_mask != ids::RXDATA_DATA_MASK ||
        !is(r[ids::STATUS], 0x14, access::ro, write_effect::ignore_without_read_effect) ||
        r[ids::STATUS].computed_mask != (ids::STATUS_BUSY_MASK | ids::STATUS_BUS_ACTIVE_MASK) ||
        r[ids::STATUS].stored_mask != ids::STATUS_ACK_ERR_MASK ||
        r[ids::RXDATA].on_read != read_effect::none || r[ids::STATUS].on_read != read_effect::none)
        throw std::invalid_argument("I2C master bank differs from the section 9 table");
}

std::optional<operation> core::decode_command(std::uint32_t cmd, bool& nack) {
    // I2CM-05: exactly one command bit, or READ with NACK; anything else is ignored.
    nack = false;
    switch (cmd & 0x1Fu) {
    case ids::CMD_START_MASK: return operation::start;
    case ids::CMD_STOP_MASK: return operation::stop;
    case ids::CMD_WRITE_MASK: return operation::write;
    case ids::CMD_READ_MASK: return operation::read;
    case ids::CMD_READ_MASK | ids::CMD_NACK_MASK: nack = true; return operation::read;
    default: return std::nullopt;
    }
}

std::uint32_t core::reg(regs::reg_id id) const {
    const auto r = bank_.peek(id);
    return r.value_valid ? r.value : 0;
}

regs::read_result core::computed_value(regs::reg_id id) const {
    if (id != ids::STATUS) return {regs::status::contract, 0, false, nullptr};
    if (!valid_) return {regs::status::blocked, 0, false, "unready_or_unknown_reset"};
    return {regs::status::ok,
            (busy_ ? ids::STATUS_BUSY_MASK : 0u) | (bus_active_ ? ids::STATUS_BUS_ACTIVE_MASK : 0u),
            true, nullptr}; // I2CM-04; BUS_ACTIVE between START and STOP
}

regs::read_receipt core::make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const {
    throw std::logic_error("no I2C master register has a read side effect");
}

regs::status core::admit_write(const regs::write_plan&) const {
    // Every store is admitted. I2CM-05 lists every ignored command; a WRITE or READ after a NACK is
    // not one of them, so it runs (I2CM-03).
    return regs::status::ok;
}

void core::start_command(const regs::write_plan& p, std::uint32_t ctrl_before, output_sink& sink) {
    if (!(ctrl_before & ids::CTRL_EN_MASK)) {
        ++counts_.cmd_ignored_disabled; // I2CM-05
        return;
    }
    command c;
    const auto op = decode_command(p.wdata, c.nack);
    if (!op) {
        ++counts_.cmd_ignored_illegal; // I2CM-05
        return;
    }
    c.op = *op;
    // I2CM-07: T = 4 x (PRESC + 1) clocks; PRESC cannot change while BUSY (I2CM-06).
    const std::uint32_t presc = reg(ids::PRESC) & ids::PRESC_PRESCALER_MASK;
    const std::uint32_t quarter = presc + 1u;
    presc_ = presc;
    started_high_ = scl_high_;
    scl_high_ = c.op == operation::stop; // how this command leaves SCL
    switch (c.op) {
    case operation::start:
        ++counts_.starts;
        // START clears ACK_ERR and sets BUS_ACTIVE on the edge BUSY rises (I2CM-08).
        bank_.apply_hw(ids::STATUS, 0, ids::STATUS_ACK_ERR_MASK); // ACK_ERR: cleared by START
        bus_active_ = true;
        break;
    case operation::stop: ++counts_.stops; break;
    case operation::write:
        // I2CM-06: TXDATA is sampled when the WRITE starts.
        c.data = std::uint8_t(reg(ids::TXDATA) & ids::TXDATA_DATA_MASK);
        ++counts_.writes;
        // I2CM-08: the ACK is sampled on the edge that starts quarter 2 of the ninth bit, two
        // quarters before the command ends, after any stretch or synchroniser wait.
        ack_pending_ = true;
        ack_lead_ = 2u * quarter;
        break;
    case operation::read: ++counts_.reads; break;
    }
    stretch_pending_ = true; // I2CM-02: a slave can hold SCL in any command
    // I2CM-04: BUSY reads 1 from the next instruction.
    busy_ = true;
    current_ = c.op;
    remaining_ = command_clocks(c.op, presc, started_high_);
    sink.emit(out_port_command, c.pack());
}

void core::add_stretch(std::uint32_t reply_input) {
    // I2CM-02, I2CM-07: the command lasts longer by the clocks a slave's stretching adds.
    const std::uint32_t s = reply::unpack(reply_input).stretch;
    remaining_ += s;
    counts_.stretch_cycles += s;
    stretch_pending_ = false;
}

void core::sample_ack(std::uint32_t reply_input) {
    // I2CM-03: a WRITE loads ACK_ERR from its ACK bit, so it reads whether the slave acknowledged
    // the last WRITE: a NACK sets it, an ACK clears it, also after an earlier NACK.
    const bool nacked = !reply::unpack(reply_input).ack;
    bank_.apply_hw(ids::STATUS, nacked ? ids::STATUS_ACK_ERR_MASK : 0u, ids::STATUS_ACK_ERR_MASK);
    if (nacked) ++counts_.nacked_writes;
    ack_pending_ = false;
}

void core::complete(std::uint32_t reply_input) {
    // I2CM-08: BUSY falls on the edge that ends the last quarter; STOP clears BUS_ACTIVE there.
    const reply r = reply::unpack(reply_input);
    switch (current_) {
    case operation::start: break;
    case operation::stop: bus_active_ = false; break;
    case operation::write: break;
    case operation::read:
        bank_.apply_hw(ids::RXDATA, r.data, ids::RXDATA_DATA_MASK); // the last byte received
        break;
    }
    busy_ = false;
    remaining_ = 0;
    ++counts_.completed;
}

void core::step(const edge_input& in, output_sink& sink) {
    if (in.input_count != 1) throw std::logic_error("the I2C master has one input port");
    if (!in.ctrl.rst_n) {
        // RST-01, RST-03: every register at its reset value; a command in progress ends.
        if (valid_ && busy_) ++counts_.aborted_by_reset;
        // Between commands the master holds SCL low, except after a STOP (I2CM-03).
        if (valid_ && (busy_ || !scl_high_)) sink.emit(out_port_release, 1u);
        bank_.reset();
        busy_ = false;
        stretch_pending_ = false;
        ack_pending_ = false;
        bus_active_ = false;
        remaining_ = 0;
        scl_high_ = true; // the reset releases both lines and sets the synchronisers to 1
        valid_ = true;
        return;
    }
    if (!valid_) return; // before the first reset edge nothing is chip behaviour
    // RST-02: boot_hold does not reset or stop a peripheral, so ctrl.boot_hold is not read here.
    if (in.receipt) throw std::logic_error("read receipt for an I2C master register");

    // Every term below is computed from the state before this edge.
    const bool busy_before = busy_;
    const std::uint32_t ctrl_before = reg(ids::CTRL);
    bool completes = false;
    if (busy_before) {
        if (stretch_pending_) add_stretch(in.inputs[in_port_reply]);
        ++counts_.busy_cycles;
        completes = --remaining_ == 0;
        if (ack_pending_ && remaining_ == ack_lead_) sample_ack(in.inputs[in_port_reply]);
    }
    if (completes) complete(in.inputs[in_port_reply]);

    if (const auto* p = in.plan) {
        const auto& r = bank_.describe().registers[p->id];
        switch (r.on_write) {
        case write_effect::assign_if_not_busy:
            // I2CM-06: CTRL and PRESC writes while BUSY = 1 are ignored.
            if (busy_before) ++counts_.config_ignored_busy;
            else bank_.apply(*p);
            break;
        case write_effect::assign_even_while_busy_sample_at_write_command_start:
            bank_.apply(*p); // I2CM-06: TXDATA writes are accepted while BUSY = 1
            break;
        case write_effect::execute_legal_command_if_enabled_and_not_busy_otherwise_ignore:
            if (busy_before) ++counts_.cmd_ignored_busy; // I2CM-04
            else start_command(*p, ctrl_before, sink);
            break;
        case write_effect::ignore_without_read_effect:
            break; // RXDATA and STATUS are RO: ignored with no side effect (section 3)
        default:
            throw std::logic_error("unexpected I2C master write effect");
        }
    }
}

void core::advance_idle(std::uint64_t n, const ctrl_state& ctrl, const std::uint32_t* inputs) {
    if (!ctrl.rst_n) throw std::logic_error("advance_idle is for running edges only");
    if (!valid_ || n == 0 || !busy_) return;
    if (stretch_pending_) add_stretch(inputs[in_port_reply]);
    if (ack_pending_ && n >= remaining_ - ack_lead_) sample_ack(inputs[in_port_reply]);
    if (n >= remaining_) {
        counts_.busy_cycles += remaining_;
        complete(inputs[in_port_reply]);
    } else {
        counts_.busy_cycles += n;
        remaining_ -= std::uint32_t(n);
    }
}

} // namespace kalam::ip::i2cm
