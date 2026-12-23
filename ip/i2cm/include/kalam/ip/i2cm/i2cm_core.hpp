// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2cm_core.hpp
// Created     : 2026-11-27
// Description : I2C master functional core.
// =============================================================================
// I2C master functional core. Spec v1.2.1 section 9 (I2C master table), I2CM-01 to I2CM-08,
// section 3, MAP-03, RST-01. One implementation shared by the UT and LT views; it knows no time,
// CPU, address or neighbour.
//
// At UT and LT the I2C bus is a transaction: each command that starts is one record. The devices'
// answer (the ACK, the byte and the clocks any stretch adds) comes back as the reply input. The
// stretch is sampled on the edge after the start and lengthens the command; a WRITE's
// ACK is sampled on the edge that starts quarter 2 of its ACK bit, 2 quarters before the end, and a
// READ's byte at the completion edge. Line edges, setup and hold times are the CX rung's.
#pragma once
#include <kalam/ip/engine.hpp>
#include <kalam/regs/bank.hpp>

#include <cstdint>
#include <optional>

namespace kalam::ip::i2cm {

// The output record ports and the input port, as the views name them.
inline constexpr std::uint32_t out_port_command = 0; // one command starts on the bus
inline constexpr std::uint32_t out_port_release = 1; // a reset lets go of both lines (value 1)
inline constexpr std::uint32_t in_port_reply = 0;    // the devices' answer to it

// The bus operation a command record carries.
enum class operation : std::uint8_t { start = 1, stop = 2, write = 3, read = 4 };

// One command as the command record carries it.
struct command {
    operation op = operation::start;
    std::uint8_t data = 0;    // WRITE: the byte sent (TXDATA when the command starts)
    bool nack = false;        // READ: the master answers NACK
    std::uint32_t pack() const;
    static command unpack(std::uint32_t value);
    bool operator==(const command& o) const {
        return op == o.op && data == o.data && nack == o.nack;
    }
};

// The reply input. A wired-AND bus with no device answering reads all ones and no ACK.
struct reply {
    static constexpr std::uint32_t max_stretch = (1u << 23) - 1;
    std::uint8_t data = 0xFF;      // READ: the byte on SDA
    bool ack = false;              // WRITE: SDA low in the ACK clock
    std::uint32_t stretch = 0;     // clocks a slave's stretching adds to the command (I2CM-07)
    std::uint32_t pack() const;
    static reply unpack(std::uint32_t value);
};

// I2CM-07: commands last whole SCL periods of 4 x (PRESC + 1) clocks, one per bit.
std::uint32_t command_periods(operation op);

// I2CM-07: quarter 2 of a bit starts on the later of PRESC + 1 clocks after quarter 1 starts and the
// third rising clock edge after SCL is high at the pin: the 2 flops of the master's SCL
// synchroniser, then the edge that acts.
inline constexpr std::uint32_t sync_clocks = 2;

// I2CM-07: the clocks quarter 1 lasts beyond PRESC + 1 when SCL goes high at the pin `held` whole
// clocks after quarter 1 starts: 0 when nothing holds the line the master releases there. With
// PRESC >= 2 and nothing held there is none. A bit that finds SCL already high never waits.
std::uint64_t q1_wait_clocks(std::uint32_t presc, std::uint64_t held = 0);

// I2CM-07: the clocks a command takes with this PRESC, before any slave stretches it. `scl_high`: SCL
// is high when it starts, after reset or a STOP, so its first bit does not wait.
std::uint32_t command_clocks(operation op, std::uint32_t presc, bool scl_high);

// What the core counted; read by the views' statistics.
struct counts {
    std::uint64_t starts = 0, stops = 0, writes = 0, reads = 0; // commands started
    std::uint64_t completed = 0;            // commands that finished on the bus
    std::uint64_t nacked_writes = 0;        // I2CM-03: ACK_ERR set
    std::uint64_t busy_cycles = 0;          // clocks with BUSY = 1 that have been applied
    std::uint64_t stretch_cycles = 0;       // of those, clocks a slave's stretching added
    std::uint64_t cmd_ignored_disabled = 0; // I2CM-05: EN = 0
    std::uint64_t cmd_ignored_busy = 0;     // I2CM-04
    std::uint64_t cmd_ignored_illegal = 0;  // I2CM-05: no, several, or NACK-alone command bits
    std::uint64_t config_ignored_busy = 0;  // I2CM-06: CTRL or PRESC while BUSY
    std::uint64_t aborted_by_reset = 0;     // a command in progress at a reset edge
};

class core final : public register_core {
    regs::bank bank_;
    bool valid_ = false;          // false until the first reset edge
    bool busy_ = false;
    bool stretch_pending_ = false; // a command started; its stretch is not yet sampled
    bool bus_active_ = false;     // between START and STOP (STATUS.BUS_ACTIVE)
    bool ack_pending_ = false;    // a WRITE whose ACK is not yet sampled
    operation current_ = operation::start;
    std::uint32_t remaining_ = 0; // edges until the completion edge, while busy
    std::uint32_t ack_lead_ = 0;  // a WRITE samples its ACK when this many edges remain
    std::uint32_t presc_ = 0;     // PRESC when the command in progress started (I2CM-06)
    bool started_high_ = true;    // SCL was high when that command started
    bool scl_high_ = true;        // between commands: SCL is high, after reset or a STOP. Every
                                  // other command ends with the master holding it low (I2CM-03)
    counts counts_;

    std::uint32_t reg(regs::reg_id) const;
    void start_command(const regs::write_plan&, std::uint32_t ctrl_before, output_sink&);
    void add_stretch(std::uint32_t reply_input);
    void sample_ack(std::uint32_t reply_input);
    void complete(std::uint32_t reply_input);

public:
    // `desc` is the instance's generated bank descriptor; it outlives the core.
    explicit core(const regs::bank_desc& desc);
    core(const core&) = delete;
    core& operator=(const core&) = delete;

    // I2CM-05: the command a CMD value names, or nothing when the value is not one command.
    static std::optional<operation> decode_command(std::uint32_t cmd, bool& nack);

    // bank_hooks
    regs::read_result computed_value(regs::reg_id) const override;
    regs::read_receipt make_receipt(regs::reg_id, std::uint64_t epoch,
                                    std::uint64_t edge) const override;
    regs::status admit_write(const regs::write_plan&) const override;

    // register_core and clocked_core
    regs::bank& registers() override { return bank_; }
    const regs::bank& registers() const override { return bank_; }
    std::size_t input_count() const override { return 1; }
    void step(const edge_input&, output_sink&) override;
    void advance_idle(std::uint64_t n, const ctrl_state&, const std::uint32_t* inputs) override;
    std::optional<std::uint64_t> next_output_edge(std::uint64_t) const override {
        // A command record goes out only on a CMD write; completion changes registers only.
        return std::nullopt;
    }
    void power_on(output_sink&) override {}

    // Observation for views, tests and statistics. Valid only after the first reset edge.
    bool ready() const { return valid_; }
    bool busy() const { return busy_; }
    bool bus_active() const { return bus_active_; }
    std::uint32_t remaining() const { return remaining_; }
    // PRESC of the last command started; it cannot change while BUSY (I2CM-06).
    std::uint32_t command_presc() const { return presc_; }
    // SCL was high when the last command started: its first bit had no wait (I2CM-07).
    bool command_found_scl_high() const { return started_high_; }
    const counts& counted() const { return counts_; }
};

} // namespace kalam::ip::i2cm
