// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2cs_core.hpp
// Created     : 2026-12-01
// Description : I2C slave functional core.
// =============================================================================
// I2C slave functional core. Spec v1.2.1 section 9 (I2C slave table and external master protocol),
// I2CS-01 to I2CS-09, TOP-02, TOP-03, section 3, RST-01 to RST-03. One implementation shared by
// the UT and LT views; it knows no time, CPU, address or neighbour.
//
// The core works on the clock. Its two inputs are the external master's SCL and SDA drive (1:
// released, 0: pulled low). The SDA line it sees is that drive AND its own (open drain, wired-AND).
// Each line passes a 2-flop synchroniser (TOP-03) and a third flop for edge detection; on each
// edge the core acts on at most one bus event, in the order START, STOP, SCL rise, SCL fall, after
// that edge's core register write (I2CS-09).
#pragma once
#include <kalam/ip/answer_check.hpp>
#include <kalam/ip/engine.hpp>
#include <kalam/regs/bank.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace kalam::ip::i2cs {

// The input ports, as the views name them.
inline constexpr std::uint32_t in_port_scl = 0; // the external master's SCL drive
inline constexpr std::uint32_t in_port_sda = 1; // the external master's SDA drive

// I2CS-05: the slave has 8 registers, so the pointer is 3 bits.
inline constexpr unsigned register_count = 8;

enum class phase : std::uint8_t { idle, receive, ack_out, send, send_ack };

// Every flop of the bus logic except the registers, at its reset value (RST-01). The synchroniser
// flops reset to 1, the idle bus.
struct bus_state {
    bool scl1 = true, scl2 = true, scl3 = true; // SCL: synchroniser, then edge-detect flop
    bool sda1 = true, sda2 = true, sda3 = true; // SDA: likewise
    phase st = phase::idle;
    std::uint8_t bits = 0;     // bits received or sent in this byte (a 4-bit counter)
    std::uint8_t shift = 0;    // the byte being received or sent
    std::uint8_t pointer = 0;  // the register pointer (I2CS-05)
    std::uint8_t acked = 0;    // bytes acknowledged since START: 0 address next, 1 pointer, 2 data
    std::uint8_t address = 0;  // the address in force for this transaction (I2CS-06)
    bool read = false;         // R/W of the address; while sending, 1 = the master's NACK
    bool sda_oe = false;       // the slave pulls SDA low (TOP-02)
    bool addressed = false;    // STATUS.ADDRESSED
    // No line changes on an edge where both lines are at these levels: every synchroniser flop
    // already holds them.
    bool settled(bool scl, bool sda_line) const {
        return scl1 == scl && scl2 == scl && scl3 == scl && sda1 == sda_line &&
               sda2 == sda_line && sda3 == sda_line;
    }
};

// REG0 to REG7 and ADDR as the bus logic sees them on one edge: after that edge's core write.
struct reg_file {
    std::array<std::uint8_t, register_count> reg{};
    std::uint8_t addr = 0;
};

// What one edge did.
struct edge_events {
    bool start = false, stop = false;
    bool discarded = false;     // I2CS-07: a START or STOP cut a byte short
    bool matched = false;       // an address byte with this slave's address (I2CS-01)
    bool other_address = false; // an address byte for another device (I2CS-01)
    bool pointer = false;       // a pointer byte (I2CS-05)
    bool wrote = false;         // a data byte written to reg[wrote_index] (I2CS-04, I2CS-07)
    std::uint8_t wrote_index = 0, wrote_byte = 0;
    bool loaded = false;        // a byte loaded to send to the master
    std::uint8_t loaded_byte = 0;
    bool master_nack = false;   // the master answered a byte it read with NACK
};

// One clock edge of the bus logic: one bus event, then the synchronisers. `scl` and `sda` are the
// external master's drive in the cycle before the edge; `regs` is the register file after this
// edge's core write, and receives the external master's write.
edge_events bus_edge(bus_state& s, bool scl, bool sda, reg_file& regs);

// The external master's commands, as the bus timing describes them (I2CM-07 quarter protocol).
enum class bus_op : std::uint8_t { start, stop, write, read };
struct bus_command {
    bus_op op = bus_op::start;
    std::uint8_t byte = 0;    // WRITE
    bool master_nack = false; // READ
};
struct command_clocks {
    std::uint32_t quarter = 1; // clocks per quarter, at least 1
    std::uint32_t q1_wait = 0; // clocks quarter 1 waits in each bit that raises SCL
    std::uint32_t sync = 2;    // flops in the master's SDA synchroniser
    bool scl_high = false;     // SCL is high when the command starts: its first bit does not wait
};
// The master's drive from `edge` on: it holds these levels in cycle `edge` and after.
struct line_drive {
    std::uint64_t edge;
    bool scl, sda;
};
struct schedule {
    std::vector<line_drive> drives;     // every change, in edge order
    std::vector<std::uint64_t> samples; // WRITE: the ACK; READ: data bits 7 to 0. The cycle whose
                                        // line level the master's sample reads.
    std::uint64_t end = 0;              // the edge that ends the command's last quarter
};
// The drive a command makes when it starts on edge `first`, with the lines at `scl` and `sda`
// before it.
schedule master_schedule(const bus_command&, const command_clocks&, std::uint64_t first, bool scl,
                         bool sda);

// What the core counted; read by the views' statistics.
struct counts {
    std::uint64_t starts = 0, stops = 0;       // conditions seen on the bus
    std::uint64_t discarded_bytes = 0;         // I2CS-07
    std::uint64_t address_matches = 0;         // I2CS-01: acknowledged
    std::uint64_t other_addresses = 0;         // I2CS-01: ignored until the next START
    std::uint64_t pointer_bytes = 0;           // I2CS-05
    std::uint64_t bytes_written = 0;           // data bytes the external master wrote
    std::uint64_t bytes_sent = 0;              // bytes loaded to send to the external master
    std::uint64_t master_nacks = 0;            // reads the external master ended with NACK
    std::uint64_t external_write_wins = 0;     // I2CS-04: a same-edge core write lost
    std::uint64_t master_wrote_set_wins = 0;   // I2CS-08: a same-edge clear lost
};

class core final : public register_core {
public:
    // A byte loaded to send, with the edge it was loaded on.
    struct load {
        std::uint64_t edge;
        std::uint8_t byte;
    };
    // The slave's SDA drive after each requested cycle, and the bytes loaded on the way.
    struct prediction {
        std::vector<bool> sda_oe;
        std::vector<load> loads;
    };

    // `desc` is the instance's generated bank descriptor; it outlives the core.
    explicit core(const regs::bank_desc& desc);
    core(const core&) = delete;
    core& operator=(const core&) = delete;

    // bank_hooks
    regs::read_result computed_value(regs::reg_id) const override;
    regs::read_receipt make_receipt(regs::reg_id, std::uint64_t epoch,
                                    std::uint64_t edge) const override;
    regs::status admit_write(const regs::write_plan&) const override;

    // register_core and clocked_core
    regs::bank& registers() override { return bank_; }
    const regs::bank& registers() const override { return bank_; }
    std::size_t input_count() const override { return 2; }
    void step(const edge_input&, output_sink&) override;
    void advance_idle(std::uint64_t n, const ctrl_state&, const std::uint32_t* inputs) override;
    void hold_reset(std::uint64_t n) override { edge_ += n; }
    std::optional<std::uint64_t> next_output_edge(std::uint64_t) const override {
        // At UT and LT the slave's SDA drive reaches the master as the views' answer to it, not as
        // an output record, so no edge changes a device-visible output.
        return std::nullopt;
    }
    void power_on(output_sink&) override {}

    // What the slave would drive on the edges after `from` (the last applied edge) if the master
    // drove `drives` and there were no core access and no other device. A copy of the bus logic
    // runs from the current state; the core does not change. Each edge uses the reset `controls`
    // has published for it; past the published range, or with no controls, the reset is taken to
    // stay as it is. Cycles at or before `from` read the current drive. Before the first reset
    // edge the slave drives nothing.
    prediction predict(std::uint64_t from, bool scl, bool sda, const std::vector<line_drive>& drives,
                       const std::vector<std::uint64_t>& cycles,
                       const control_frame* controls = nullptr) const;

    // Observation for views, tests and statistics. Valid only after the first reset edge.
    bool ready() const { return valid_; }
    // ADDR's generated reset value: the address after reset (section 9).
    unsigned reset_address() const { return reset_address_; }
    const bus_state& bus_logic() const { return bus_; }
    const counts& counted() const { return counts_; }
    // The most recent bytes loaded to send (at most 64), oldest first.
    const std::deque<load>& loads() const { return loads_; }
    // Whether the slave pulled SDA low, by cycle.
    const pin_history& sda_low() const { return sda_low_; }

private:
    regs::bank bank_;
    bool valid_ = false; // false until the first reset edge
    bus_state bus_;
    std::uint8_t reset_address_;
    std::uint64_t edge_ = 0; // the last edge applied
    counts counts_;
    std::deque<load> loads_;
    pin_history sda_low_{false}; // TOP-02: released until the slave drives it

    reg_file file() const;
    reg_file reset_file() const; // RST-03
    void run_edge(const regs::write_plan*, bool scl, bool sda);
};

} // namespace kalam::ip::i2cs
