// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2cs_core.cpp
// Created     : 2026-12-01
// Description : I2C slave functional core.
// =============================================================================
// I2C slave functional core. Spec v1.2.1: I2C slave table and external master protocol (section 9),
// I2CS-01 to I2CS-09, TOP-02, TOP-03, section 3 access rules, RST-01 to RST-03.
#include <kalam/ip/i2cs/i2cs_core.hpp>
#include <kalam/regs/generated/ids.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace kalam::ip::i2cs {

namespace ids = kalam::regs::i2cs;
using regs::access;
using regs::read_effect;
using regs::write_effect;

// ---- bus logic ------------------------------------------------------------------------------

namespace {
void load_byte(bus_state& n, edge_events& ev, std::uint8_t byte) {
    // Send `byte`, MSB first: its bit 7 goes on SDA now, while SCL is low (TOP-02: 0 pulls low).
    n.st = phase::send;
    n.shift = byte;
    n.sda_oe = (byte & 0x80u) == 0;
    n.bits = 1;
    ev.loaded = true;
    ev.loaded_byte = byte;
}
} // namespace

edge_events bus_edge(bus_state& s, bool scl, bool sda, reg_file& regs) {
    edge_events ev;
    // Every term below is computed from the flops before this edge.
    const bus_state b = s;
    const bool rise = !b.scl3 && b.scl2;
    const bool fall = b.scl3 && !b.scl2;
    const bool start = b.scl2 && b.scl3 && b.sda3 && !b.sda2; // SDA falls while SCL is high
    const bool stop = b.scl2 && b.scl3 && !b.sda3 && b.sda2;  // SDA rises while SCL is high

    if (start) {
        // A START or repeated START. I2CS-06: the ADDR in force from here, including a core write
        // on this edge. I2CS-07: a byte not yet complete is discarded. The SCL rise that precedes
        // a condition counts as one bit, so a byte was cut short only when more than one is in.
        ev.start = true;
        ev.discarded = b.st == phase::receive && b.bits > 1;
        s.st = phase::receive;
        s.bits = 0;
        s.shift = 0;
        s.acked = 0;
        s.address = regs.addr;
        s.addressed = false;
        s.sda_oe = false;
    } else if (stop) {
        ev.stop = true;
        ev.discarded = b.st == phase::receive && b.bits > 1; // I2CS-07, as for START
        s.st = phase::idle;
        s.addressed = false;
        s.sda_oe = false;
    } else if (rise) {
        // Sample SDA on SCL rising.
        if (b.st == phase::receive) {
            s.shift = std::uint8_t((b.shift << 1) | (b.sda2 ? 1u : 0u));
            s.bits = std::uint8_t((b.bits + 1u) & 0xFu);
        } else if (b.st == phase::send_ack) {
            s.read = b.sda2; // 1: the master answered NACK
        }
    } else if (fall) {
        // SDA changes only while SCL is low.
        switch (b.st) {
        case phase::receive:
            if (b.bits != 8) break;
            if (b.acked == 0) { // the address byte
                if ((b.shift >> 1) == b.address) {
                    ev.matched = true; // I2CS-01
                    s.addressed = true;
                    s.read = (b.shift & 1u) != 0;
                    s.st = phase::ack_out;
                    s.sda_oe = true;
                    s.acked = 1;
                } else {
                    ev.other_address = true; // I2CS-01: no ACK; ignore until the next START
                    s.st = phase::idle;
                }
                break;
            }
            if (b.acked == 1) {
                ev.pointer = true;
                s.pointer = b.shift & 0x7u; // I2CS-05: pointer = byte mod 8, acknowledged
            } else {
                // I2CS-07: all 8 bits are in. I2CS-04: written after the core's write on this
                // edge, so the external master wins.
                ev.wrote = true;
                ev.wrote_index = b.pointer;
                ev.wrote_byte = b.shift;
                regs.reg[b.pointer] = b.shift;
                s.pointer = (b.pointer + 1u) & 0x7u; // wraps 7 -> 0
            }
            s.st = phase::ack_out;
            s.sda_oe = true;
            s.acked = 2;
            break;
        case phase::ack_out:
            // The ACK bit has been clocked: release SDA.
            s.sda_oe = false;
            s.bits = 0;
            s.shift = 0;
            if (b.acked == 1 && b.read) load_byte(s, ev, regs.reg[b.pointer]); // REG[pointer]
            else s.st = phase::receive;
            break;
        case phase::send:
            if (b.bits < 8) {
                s.shift = std::uint8_t(b.shift << 1);
                s.sda_oe = (b.shift & 0x40u) == 0;
                s.bits = std::uint8_t(b.bits + 1u);
            } else {
                s.sda_oe = false; // release SDA for the master's ACK or NACK
                s.st = phase::send_ack;
            }
            break;
        case phase::send_ack:
            // Section 9: the pointer advances after each byte sent, wrapping 7 -> 0. The edge is
            // provisional (PROVISIONAL-I2C-SLAVE-READ-POINTER).
            s.pointer = (b.pointer + 1u) & 0x7u;
            if (!b.read) {
                load_byte(s, ev, regs.reg[s.pointer]); // ACK: the next register
            } else {
                ev.master_nack = true; // NACK: the read is over
                s.st = phase::idle;
                s.sda_oe = false;
            }
            break;
        case phase::idle: break;
        }
    }

    // TOP-03: 2-flop synchronisers plus the edge-detect flop. The SDA line is wired-AND (TOP-02):
    // the master's drive and the slave's own, as it was in the cycle before this edge.
    s.scl3 = b.scl2;
    s.scl2 = b.scl1;
    s.scl1 = scl;
    s.sda3 = b.sda2;
    s.sda2 = b.sda1;
    s.sda1 = sda && !b.sda_oe;
    return ev;
}

// ---- the master's drive ---------------------------------------------------------------------

schedule master_schedule(const bus_command& c, const command_clocks& t, std::uint64_t first,
                         bool scl, bool sda) {
    if (t.quarter == 0) throw std::invalid_argument("a quarter is at least one clock");
    schedule out;
    const std::uint64_t q = t.quarter;
    const unsigned nbits = c.op == bus_op::write || c.op == bus_op::read ? 9u : 1u;
    auto drive = [&](std::uint64_t edge, bool new_scl, bool new_sda) {
        if (new_scl == scl && new_sda == sda) return;
        scl = new_scl;
        sda = new_sda;
        out.drives.push_back({edge, scl, sda});
    };
    auto sample = [&](std::uint64_t q2) {
        // The master reads the line through its synchroniser: as it was `sync + 1` cycles before.
        const std::uint64_t lag = std::uint64_t(t.sync) + 1;
        out.samples.push_back(q2 >= lag ? q2 - lag : 0);
    };
    std::uint64_t q0 = first;
    for (unsigned b = 0; b < nbits; ++b) {
        // I2CM-07: quarter 1 waits in each bit that raises SCL.
        const std::uint64_t wait = b == 0 && t.scl_high ? 0 : t.q1_wait;
        const std::uint64_t q1 = q0 + q, q2 = q1 + q + wait, q3 = q2 + q;
        switch (c.op) {
        case bus_op::start:
            drive(q0, scl, true);  // release SDA (SCL may be low: a repeated START)
            drive(q1, true, sda);  // release SCL
            drive(q2, scl, false); // SDA falls while SCL is high: START
            drive(q3, false, sda);
            break;
        case bus_op::stop:
            drive(q0, scl, false);
            drive(q1, true, sda);
            drive(q2, scl, true); // SDA rises while SCL is high: STOP
            break;
        case bus_op::write:
            // Data bits MSB first; the ACK bit releases SDA and samples it.
            drive(q0, scl, b < 8 ? ((c.byte >> (7 - b)) & 1u) != 0 : true);
            drive(q1, true, sda);
            if (b == 8) sample(q2);
            drive(q3, false, sda);
            break;
        case bus_op::read:
            // Data bits: SDA released and sampled; the ACK bit pulls it low unless NACK.
            drive(q0, scl, b < 8 ? true : c.master_nack);
            drive(q1, true, sda);
            if (b < 8) sample(q2);
            drive(q3, false, sda);
            break;
        }
        q0 = q3 + q;
    }
    out.end = q0;
    return out;
}

// ---- core -----------------------------------------------------------------------------------

namespace {
bool is(const regs::reg_desc& r, std::uint32_t offset, access mode, write_effect w) {
    return r.offset == offset && r.mode == mode && r.on_write == w && r.on_read == read_effect::none;
}
} // namespace

core::core(const regs::bank_desc& desc) : bank_(desc, *this) {
    if (std::strcmp(desc.ip, "i2c_slave") != 0) throw std::invalid_argument("not an I2C slave bank");
    if (desc.count != 10) throw std::invalid_argument("I2C slave bank must have ten registers");
    const regs::reg_desc* r = desc.registers;
    // The section 9 table, as the core implements it: anything else is another IP.
    for (regs::reg_id i = 0; i < register_count; ++i)
        if (!is(r[i], 4 * i, access::rw, write_effect::assign_external_master_wins_same_cycle) ||
            r[i].writable_mask != 0xFFu || r[i].stored_mask != 0xFFu || r[i].computed_mask != 0)
            throw std::invalid_argument("I2C slave bank differs from the section 9 table");
    if (!is(r[ids::ADDR], 0x20, access::rw, write_effect::assign_address_effective_at_next_start) ||
        r[ids::ADDR].writable_mask != ids::ADDR_ADDRESS_MASK ||
        r[ids::ADDR].stored_mask != ids::ADDR_ADDRESS_MASK ||
        r[ids::ADDR].reset_type != regs::reset_kind::specified ||
        !is(r[ids::STATUS], 0x24, access::mixed,
            write_effect::clear_master_wrote_where_one_external_write_wins_same_edge) ||
        r[ids::STATUS].stored_mask != ids::STATUS_MASTER_WROTE_MASK ||
        r[ids::STATUS].w1c_mask != ids::STATUS_MASTER_WROTE_MASK ||
        r[ids::STATUS].writable_mask != 0 ||
        r[ids::STATUS].computed_mask != ids::STATUS_ADDRESSED_MASK)
        throw std::invalid_argument("I2C slave bank differs from the section 9 table");
    reset_address_ = std::uint8_t(r[ids::ADDR].reset_value & ids::ADDR_ADDRESS_MASK);
}

regs::read_result core::computed_value(regs::reg_id id) const {
    if (id != ids::STATUS) return {regs::status::contract, 0, false, nullptr};
    if (!valid_) return {regs::status::blocked, 0, false, "unready_or_unknown_reset"};
    return {regs::status::ok, bus_.addressed ? ids::STATUS_ADDRESSED_MASK : 0u, true, nullptr};
}

regs::read_receipt core::make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const {
    throw std::logic_error("no I2C slave register has a read side effect");
}

regs::status core::admit_write(const regs::write_plan&) const {
    return regs::status::ok; // every store is admitted; the same-edge rules apply at the edge
}

reg_file core::file() const {
    reg_file f;
    for (regs::reg_id i = 0; i < register_count; ++i) {
        const auto v = bank_.peek(i);
        f.reg[i] = std::uint8_t(v.value_valid ? v.value : 0);
    }
    const auto a = bank_.peek(ids::ADDR);
    f.addr = std::uint8_t(a.value_valid ? a.value : 0);
    return f;
}

reg_file core::reset_file() const {
    reg_file f;
    const regs::reg_desc* r = bank_.describe().registers;
    for (regs::reg_id i = 0; i < register_count; ++i) f.reg[i] = std::uint8_t(r[i].reset_value);
    f.addr = reset_address_;
    return f;
}

void core::run_edge(const regs::write_plan* p, bool scl, bool sda) {
    // 1. The core's register write, so the bus logic sees it: a byte sent to the master and a
    // START's address include a store on the same edge.
    int core_reg = -1;
    bool core_clear = false;
    if (p) {
        const auto& r = bank_.describe().registers[p->id];
        switch (r.on_write) {
        case write_effect::assign_external_master_wins_same_cycle:
            bank_.apply(*p);
            core_reg = int(p->id);
            break;
        case write_effect::assign_address_effective_at_next_start:
            bank_.apply(*p); // I2CS-06: the bus logic takes it at the next START
            break;
        case write_effect::clear_master_wrote_where_one_external_write_wins_same_edge:
            bank_.apply(*p); // MASTER_WROTE is W1C; ADDRESSED is read-only
            core_clear = (p->w1c_bits & ids::STATUS_MASTER_WROTE_MASK) != 0;
            break;
        default: throw std::logic_error("unexpected I2C slave write effect");
        }
    }
    // 2. One bus event.
    reg_file f = file();
    const edge_events ev = bus_edge(bus_, scl, sda, f);
    if (ev.wrote) {
        // I2CS-04: the master's byte lands after the core's write; I2CS-08: MASTER_WROTE is set
        // after the core's clear, so set wins.
        bank_.apply_hw(regs::reg_id(ev.wrote_index), ev.wrote_byte, 0xFFu);
        bank_.apply_hw(ids::STATUS, ids::STATUS_MASTER_WROTE_MASK, ids::STATUS_MASTER_WROTE_MASK);
        ++counts_.bytes_written;
        if (core_reg == int(ev.wrote_index)) ++counts_.external_write_wins;
        if (core_clear) ++counts_.master_wrote_set_wins;
    }
    counts_.starts += ev.start;
    counts_.stops += ev.stop;
    counts_.discarded_bytes += ev.discarded;
    counts_.address_matches += ev.matched;
    counts_.other_addresses += ev.other_address;
    counts_.pointer_bytes += ev.pointer;
    counts_.master_nacks += ev.master_nack;
    if (ev.loaded) {
        ++counts_.bytes_sent;
        loads_.push_back({edge_, ev.loaded_byte});
        if (loads_.size() > 64) loads_.pop_front();
    }
    sda_low_.record(edge_, bus_.sda_oe);
}

void core::step(const edge_input& in, output_sink&) {
    if (in.input_count != 2) throw std::logic_error("the I2C slave has two input ports");
    edge_ = in.edge;
    if (!in.ctrl.rst_n) {
        // RST-01, RST-03: every register and flop at its reset value, synchronisers included.
        bank_.reset();
        bus_ = bus_state{};
        bus_.address = reset_address_;
        sda_low_.record(edge_, false);
        valid_ = true;
        return;
    }
    if (!valid_) return; // before the first reset edge nothing is chip behaviour
    // RST-02: boot_hold does not reset or stop a peripheral, so ctrl.boot_hold is not read here.
    if (in.receipt) throw std::logic_error("read receipt for an I2C slave register");
    run_edge(in.plan, in.inputs[in_port_scl] != 0, in.inputs[in_port_sda] != 0);
}

void core::advance_idle(std::uint64_t n, const ctrl_state& ctrl, const std::uint32_t* inputs) {
    if (!ctrl.rst_n) throw std::logic_error("advance_idle is for running edges only");
    const bool scl = inputs[in_port_scl] != 0, sda = inputs[in_port_sda] != 0;
    for (; n > 0 && valid_; --n) {
        // Once every synchroniser flop holds the line levels no event can happen, so the
        // remaining edges change nothing (the SDA line includes the slave's own drive, which only
        // an event changes).
        if (bus_.settled(scl, sda && !bus_.sda_oe)) break;
        ++edge_;
        run_edge(nullptr, scl, sda);
    }
    edge_ += n;
}

core::prediction core::predict(std::uint64_t from, bool scl, bool sda,
                               const std::vector<line_drive>& drives,
                               const std::vector<std::uint64_t>& cycles,
                               const control_frame* controls) const {
    prediction out;
    out.sda_oe.assign(cycles.size(), false);
    if (!valid_ || cycles.empty()) return out;
    bus_state s = bus_;
    reg_file f = file();
    bool reset = controls && from > 0 && controls->published(from - 1) &&
                 !controls->at(from - 1).rst_n;
    for (std::size_t i = 0; i < cycles.size(); ++i)
        if (cycles[i] <= from) out.sda_oe[i] = s.sda_oe;
    const std::uint64_t last = *std::max_element(cycles.begin(), cycles.end());
    std::size_t next = 0; // the first drive not yet in force
    for (std::uint64_t k = from + 1; k <= last; ++k) {
        // Edge k samples the drive of cycle k - 1.
        while (next < drives.size() && drives[next].edge <= k - 1) {
            scl = drives[next].scl;
            sda = drives[next].sda;
            ++next;
        }
        // Edge k uses ctrl(k - 1). `same_to` is the last edge known to use the same controls.
        std::uint64_t same_to = no_cycle;
        if (controls && controls->published(k - 1)) {
            reset = !controls->at(k - 1).rst_n;
            const std::uint64_t through = controls->constant_through(k - 1);
            if (controls->published(through + 1)) same_to = through + 1;
        }
        if (reset) {
            // RST-01, RST-03: as step() leaves them.
            s = bus_state{};
            s.address = reset_address_;
            f = reset_file();
        }
        if (reset || s.settled(scl, sda && !s.sda_oe)) {
            // Nothing changes until the next drive is sampled, on the edge after it, or the
            // controls change.
            std::uint64_t until = next < drives.size() ? drives[next].edge + 1 : last + 1;
            if (same_to != no_cycle) until = std::min(until, same_to + 1);
            for (std::size_t i = 0; i < cycles.size(); ++i)
                if (cycles[i] >= k && cycles[i] < until) out.sda_oe[i] = s.sda_oe;
            k = until - 1;
            continue;
        }
        const edge_events ev = bus_edge(s, scl, sda, f);
        if (ev.loaded) out.loads.push_back({k, ev.loaded_byte});
        for (std::size_t i = 0; i < cycles.size(); ++i)
            if (cycles[i] == k) out.sda_oe[i] = s.sda_oe;
    }
    return out;
}

} // namespace kalam::ip::i2cs
