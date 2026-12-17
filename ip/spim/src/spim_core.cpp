// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spim_core.cpp
// Created     : 2026-11-27
// Description : SPI master functional core.
// =============================================================================
// SPI master functional core. Spec v1.2.1: SPI master table (section 8), SPIM-01 to SPIM-07,
// section 3 access rules, KSB-03, RST-01, RST-02, RST-03.
#include <kalam/ip/spim/spim_core.hpp>
#include <kalam/regs/generated/ids.hpp>

#include <cstring>
#include <stdexcept>

namespace kalam::ip::spim {

namespace ids = kalam::regs::spim;
using regs::access;
using regs::read_effect;
using regs::write_effect;

std::uint8_t wire_order(std::uint8_t value, bool lsb_first) {
    if (!lsb_first) return value;
    std::uint8_t r = 0;
    for (unsigned i = 0; i < 8; ++i)
        if (value & (1u << i)) r = std::uint8_t(r | (0x80u >> i));
    return r;
}

int transfer::selected() const {
    for (std::uint32_t i = 0; i < chip_selects; ++i)
        if (!(cs_n & (1u << i))) return int(i);
    return -1;
}

std::uint32_t transfer::pack() const {
    return std::uint32_t(mosi) | std::uint32_t(cpha) << 8 | std::uint32_t(cpol) << 9 |
           std::uint32_t(cs_n & cs_n_idle) << 10 | std::uint32_t(clkdiv) << 12;
}

transfer transfer::unpack(std::uint32_t v) {
    transfer t;
    t.mosi = std::uint8_t(v & 0xFFu);
    t.cpha = (v >> 8) & 1u;
    t.cpol = (v >> 9) & 1u;
    t.cs_n = std::uint8_t((v >> 10) & cs_n_idle);
    t.clkdiv = std::uint8_t((v >> 12) & 0xFFu);
    return t;
}

namespace {
bool is(const regs::reg_desc& r, std::uint32_t offset, access mode, write_effect w) {
    return r.offset == offset && r.mode == mode && r.on_write == w;
}
} // namespace

core::core(const regs::bank_desc& desc) : bank_(desc, *this) {
    if (std::strcmp(desc.ip, "spi_master") != 0) throw std::invalid_argument("not an SPI master bank");
    if (desc.count != 5) throw std::invalid_argument("SPI master bank must have five registers");
    const regs::reg_desc* r = desc.registers;
    // The section 8 table, as the core implements it: anything else is another IP.
    if (!is(r[ids::CTRL], 0x00, access::rw, write_effect::assign_if_not_busy) ||
        r[ids::CTRL].writable_mask != 0x3Fu ||
        !is(r[ids::CLKDIV], 0x04, access::rw, write_effect::assign_if_not_busy) ||
        r[ids::CLKDIV].writable_mask != ids::CLKDIV_DIVISOR_MASK ||
        !is(r[ids::TXDATA], 0x08, access::wo,
            write_effect::start_byte_transfer_if_enabled_and_not_busy) ||
        !is(r[ids::RXDATA], 0x0C, access::ro, write_effect::ignore_without_read_effect) ||
        r[ids::RXDATA].on_read != read_effect::clear_rx_valid ||
        r[ids::RXDATA].stored_mask != ids::RXDATA_DATA_MASK ||
        !is(r[ids::STATUS], 0x10, access::ro, write_effect::ignore_without_read_effect) ||
        r[ids::STATUS].computed_mask != ids::STATUS_BUSY_MASK ||
        r[ids::STATUS].stored_mask != ids::STATUS_RX_VALID_MASK)
        throw std::invalid_argument("SPI master bank differs from the section 8 table");
}

regs::read_result core::computed_value(regs::reg_id id) const {
    if (id != ids::STATUS) return {regs::status::contract, 0, false, nullptr};
    if (!valid_) return {regs::status::blocked, 0, false, "unready_or_unknown_reset"};
    return {regs::status::ok, busy_ ? ids::STATUS_BUSY_MASK : 0u, true, nullptr}; // SPIM-02
}

regs::read_receipt core::make_receipt(regs::reg_id id, std::uint64_t epoch,
                                      std::uint64_t edge) const {
    // KSB-03, SPIM-07: reading RXDATA clears RX_VALID at the closing edge.
    if (id == ids::RXDATA) return {id, epoch, edge, 0};
    throw std::logic_error("only RXDATA has a read side effect");
}

regs::status core::admit_write(const regs::write_plan&) const { return regs::status::ok; }

std::uint32_t core::ctrl() const {
    const auto r = bank_.peek(ids::CTRL);
    return r.value_valid ? r.value : 0;
}

std::uint8_t core::cs_n_of(std::uint32_t c) const {
    // SPIM-04: only CS_ASSERT drives a chip select low; CS_SEL picks which one.
    if (!(c & ids::CTRL_CS_ASSERT_MASK)) return cs_n_idle;
    return std::uint8_t(cs_n_idle & ~((c & ids::CTRL_CS_SEL_MASK) ? 0x2u : 0x1u));
}

void core::power_on(output_sink& sink) {
    if (cs_published_) return;
    // The value the reset state implies (contract R2): CTRL resets to 0, so neither select is low.
    last_cs_n_ = cs_n_of(bank_.describe().registers[ids::CTRL].reset_value);
    cs_published_ = true;
    sink.emit(out_port_cs_n, last_cs_n_);
}

void core::publish_cs(output_sink& sink) {
    const std::uint8_t cs = cs_n_of(ctrl());
    if (!cs_published_ || cs != last_cs_n_) sink.emit(out_port_cs_n, cs);
    last_cs_n_ = cs;
    cs_published_ = true;
}

void core::complete(std::uint32_t miso) {
    // SPIM-06, SPIM-07: on the completion edge BUSY falls, RXDATA is loaded (overwritten even if
    // RX_VALID is set) and RX_VALID is set, together. LSB_FIRST cannot change while BUSY.
    const bool lsb = ctrl() & ids::CTRL_LSB_FIRST_MASK;
    bank_.apply_hw(ids::RXDATA, wire_order(std::uint8_t(miso & 0xFFu), lsb),
                   ids::RXDATA_DATA_MASK);
    bank_.apply_hw(ids::STATUS, ids::STATUS_RX_VALID_MASK, ids::STATUS_RX_VALID_MASK);
    busy_ = false;
    remaining_ = 0;
    ++counts_.completed;
}

void core::step(const edge_input& in, output_sink& sink) {
    if (in.input_count != 1) throw std::logic_error("the SPI master has one input port");
    if (!in.ctrl.rst_n) {
        // RST-01, RST-03: every register at its reset value; a transfer in progress ends.
        if (valid_ && busy_) ++counts_.aborted_by_reset;
        bank_.reset();
        busy_ = false;
        remaining_ = 0;
        valid_ = true;
        publish_cs(sink);
        return;
    }
    if (!valid_) return; // before the first reset edge nothing is chip behaviour
    // RST-02: boot_hold does not reset or stop a peripheral, so ctrl.boot_hold is not read here.

    // Every term below is computed from the state before this edge.
    const bool busy_before = busy_;
    const std::uint32_t ctrl_before = ctrl();
    bool completes = false;
    if (busy_before) {
        ++counts_.busy_cycles;
        completes = --remaining_ == 0;
    }

    if (const auto* r = in.receipt) {
        if (r->id != ids::RXDATA) throw std::logic_error("read receipt for a register without a read effect");
        bank_.apply_hw(ids::STATUS, 0, ids::STATUS_RX_VALID_MASK); // KSB-03, SPIM-07
    }
    // SPIM-07: a completion on the clock RXDATA is read wins, so RX_VALID ends set.
    if (completes) complete(in.inputs[in_port_miso]);

    if (const auto* p = in.plan) {
        const auto& r = bank_.describe().registers[p->id];
        switch (r.on_write) {
        case write_effect::assign_if_not_busy:
            // SPIM-03: CTRL and CLKDIV writes while BUSY = 1 are ignored.
            if (busy_before) ++counts_.config_ignored_busy;
            else bank_.apply(*p);
            break;
        case write_effect::start_byte_transfer_if_enabled_and_not_busy:
            if (busy_before) {
                ++counts_.tx_ignored_busy; // section 8: ignored while BUSY = 1
            } else if (!(ctrl_before & ids::CTRL_EN_MASK)) {
                ++counts_.tx_ignored_disabled; // SPIM-05: no transfer, BUSY stays 0
            } else {
                // SPIM-02: BUSY reads 1 from the next instruction; SPIM-06: 16 x (CLKDIV + 1).
                transfer t;
                t.mosi = wire_order(std::uint8_t(p->wdata & ids::TXDATA_DATA_MASK),
                                    ctrl_before & ids::CTRL_LSB_FIRST_MASK);
                t.cpha = ctrl_before & ids::CTRL_CPHA_MASK;
                t.cpol = ctrl_before & ids::CTRL_CPOL_MASK;
                t.cs_n = cs_n_of(ctrl_before);
                const auto div = bank_.peek(ids::CLKDIV);
                t.clkdiv = std::uint8_t(div.value_valid ? div.value : 0);
                busy_ = true;
                remaining_ = t.clocks();
                ++counts_.transfers;
                sink.emit(out_port_transfer, t.pack());
            }
            break;
        case write_effect::ignore_without_read_effect:
            break; // RXDATA and STATUS are RO: ignored with no side effect (section 3)
        default:
            throw std::logic_error("unexpected SPI master write effect");
        }
    }
    publish_cs(sink);
}

void core::advance_idle(std::uint64_t n, const ctrl_state& ctrl, const std::uint32_t* inputs) {
    if (!ctrl.rst_n) throw std::logic_error("advance_idle is for running edges only");
    if (!valid_ || n == 0 || !busy_) return;
    if (n >= remaining_) {
        counts_.busy_cycles += remaining_;
        complete(inputs[in_port_miso]);
    } else {
        counts_.busy_cycles += n;
        remaining_ -= std::uint32_t(n);
    }
}

} // namespace kalam::ip::spim
