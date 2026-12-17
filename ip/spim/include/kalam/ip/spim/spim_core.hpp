// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spim_core.hpp
// Created     : 2026-11-27
// Description : SPI master functional core interface.
// =============================================================================
// SPI master functional core. Spec v1.2.1 section 8 (SPI master table), SPIM-01 to SPIM-07,
// section 3, MAP-03, KSB-03, RST-01. One implementation shared by the UT and LT views; it knows no
// time, CPU, address or neighbour.
//
// At UT and LT the SPI bus is a transaction: the chip selects are one record, and each transfer is
// one record carrying the byte in wire order and the mode. The device's reply (the byte it drove on
// MISO, in wire order) comes back as the MISO input, sampled at the completion edge. Pin edges
// (spim_sclk, spim_mosi, SPIM-03's idle level) belong to the CX rung.
#pragma once
#include <kalam/ip/engine.hpp>
#include <kalam/regs/bank.hpp>

#include <cstdint>
#include <optional>

namespace kalam::ip::spim {

// Output record ports and the input port, as the views name them.
inline constexpr std::uint32_t out_port_cs_n = 0;     // spim_cs_n[1:0], active low
inline constexpr std::uint32_t out_port_transfer = 1; // one byte transfer starts (a packed frame)
inline constexpr std::uint32_t in_port_miso = 0;      // the byte the selected device drove

// The two chip selects of the specification-default configuration (spim_cs_n, section 2).
inline constexpr std::uint32_t chip_selects = 2;
inline constexpr std::uint32_t cs_n_idle = 0x3;

// Bit order on the wire (SPIM-01): a wire byte holds the bits in the order they cross the pin,
// bit 7 first. MSB-first leaves a byte unchanged; LSB-first reverses it, in both directions.
std::uint8_t wire_order(std::uint8_t value, bool lsb_first);

// One transfer as the transfer record carries it.
struct transfer {
    std::uint8_t mosi = 0;     // wire order
    bool cpha = false, cpol = false;
    std::uint8_t cs_n = cs_n_idle; // the chip selects during the transfer
    std::uint8_t clkdiv = 0;
    // SPIM-06: the transfer lasts 16 x (CLKDIV + 1) clocks.
    std::uint32_t clocks() const { return 16u * (std::uint32_t(clkdiv) + 1u); }
    // The chip select held low, or -1 when none is.
    int selected() const;
    std::uint32_t pack() const;
    static transfer unpack(std::uint32_t value);
    bool operator==(const transfer& o) const {
        return mosi == o.mosi && cpha == o.cpha && cpol == o.cpol && cs_n == o.cs_n &&
               clkdiv == o.clkdiv;
    }
};

// What the core counted; read by the views' statistics.
struct counts {
    std::uint64_t transfers = 0;          // started
    std::uint64_t completed = 0;          // RXDATA loaded
    std::uint64_t busy_cycles = 0;        // clocks with BUSY = 1 that have been applied
    std::uint64_t tx_ignored_disabled = 0; // SPIM-05
    std::uint64_t tx_ignored_busy = 0;     // TXDATA while BUSY (section 8 table)
    std::uint64_t config_ignored_busy = 0; // CTRL or CLKDIV while BUSY (SPIM-03)
    std::uint64_t aborted_by_reset = 0;    // a transfer in progress at a reset edge
};

class core final : public register_core {
    regs::bank bank_;
    bool valid_ = false;          // false until the first reset edge
    bool busy_ = false;
    std::uint32_t remaining_ = 0; // edges until the completion edge, while busy
    std::uint8_t last_cs_n_ = cs_n_idle;
    bool cs_published_ = false;
    counts counts_;

    std::uint32_t ctrl() const;
    std::uint8_t cs_n_of(std::uint32_t ctrl) const;
    void publish_cs(output_sink&);
    void complete(std::uint32_t miso);

public:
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
    std::size_t input_count() const override { return 1; }
    void step(const edge_input&, output_sink&) override;
    void advance_idle(std::uint64_t n, const ctrl_state&, const std::uint32_t* inputs) override;
    std::optional<std::uint64_t> next_output_edge(std::uint64_t) const override {
        // The chip selects change only through CTRL writes and reset, and a transfer record only
        // through TXDATA writes; completion changes registers, not a device-visible output.
        return std::nullopt;
    }
    void power_on(output_sink&) override;

    // Observation for views, tests and statistics. Valid only after the first reset edge.
    bool ready() const { return valid_; }
    bool busy() const { return busy_; }
    std::uint32_t remaining() const { return remaining_; }
    std::uint8_t cs_n() const { return last_cs_n_; }
    const counts& counted() const { return counts_; }
};

} // namespace kalam::ip::spim
