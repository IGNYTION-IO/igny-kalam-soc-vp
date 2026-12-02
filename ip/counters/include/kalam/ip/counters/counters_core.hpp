// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : counters_core.hpp
// Created     : 2026-11-14
// Description : Counters functional core: 64-bit CYCLE and INSTRET.
// =============================================================================
// Counters functional core. Spec v1.1 section 7 (counters), CNT-01..CNT-06, CORE-11, CORE-13,
// RST-01, RST-02 and the section 3 access rules. One implementation shared by the UT and LT views;
// it knows no time, CPU, address or neighbour. The retirement it counts arrives in the shared
// control frame (ctrl(c).retire, the retirement intent of the instruction that closes cycle c).
#pragma once
#include <kalam/ip/engine.hpp>
#include <kalam/regs/bank.hpp>

#include <cstdint>
#include <optional>

namespace kalam::ip::counters {

// What advances CYCLE at a running edge.
enum class cycle_source : std::uint8_t {
    every_clock,  // CNT-01: every clock out of reset and boot_hold, halted clocks included
    retired_only  // the UT abstraction (deviation UT-CYCLE-IS-INSTRET): CYCLE counts retirements
};

class core final : public register_core {
public:
    // One 64-bit counter with its latched high half (CNT-03, CNT-06).
    struct counter {
        std::uint64_t value = 0;
        std::uint32_t high_latch = 0;
        bool latched = false;     // a _LO read has latched the high half since the last rst_n reset
        bool conditional = false; // latched before a boot_hold period, not since (CNT-05)
    };

    // `desc` is the instance's generated bank descriptor; it outlives the core.
    core(const regs::bank_desc& desc, cycle_source source);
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
    std::size_t input_count() const override { return 0; }
    void step(const edge_input&, output_sink&) override;
    void advance_idle(std::uint64_t n, const ctrl_state&, const std::uint32_t* inputs) override;
    std::optional<std::uint64_t> next_output_edge(std::uint64_t) const override {
        return std::nullopt; // the counters drive no device-visible output
    }
    void power_on(output_sink&) override {} // no outputs, so nothing to drive before reset

    // True for CYCLE_LO and CYCLE_HI: the registers whose meaning differs at UT.
    bool is_cycle_register(regs::reg_id) const;

    // Observation for tests and statistics. Valid only after the first reset edge.
    bool ready() const { return valid_; }
    cycle_source source() const { return source_; }
    const counter& cycle() const { return cycle_; }
    const counter& instret() const { return instret_; }

private:
    regs::bank bank_;
    cycle_source source_;
    counter cycle_, instret_;
    bool valid_ = false; // false until the first reset edge
};

} // namespace kalam::ip::counters
