// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : simctl_core.hpp
// Created     : 2026-11-27
// Description : Simulation control functional core: PUTC and EXIT.
// =============================================================================
// Simulation control functional core. Spec v1.2.1 section 7 (simulation control), SIM-01, CORE-13,
// section 3 access rules. One implementation shared by the UT and LT views; it knows no time, CPU,
// address or neighbour, and it never ends the run: it reports what a committed store asks for.
#pragma once
#include <kalam/ip/engine.hpp>
#include <kalam/regs/bank.hpp>

#include <cstdint>
#include <optional>

namespace kalam::ip::simctl {

// Output record ports, as the views name them. Each record is one event, not a level: two equal
// characters are two records.
inline constexpr std::uint32_t out_port_putc = 0; // value: the character, PUTC bits [7:0]
inline constexpr std::uint32_t out_port_exit = 1; // value: the EXIT code, 0 = pass

class core final : public register_core {
    regs::bank bank_;
    bool valid_ = false; // false until the first reset edge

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
    std::size_t input_count() const override { return 0; }
    void step(const edge_input&, output_sink&) override;
    void advance_idle(std::uint64_t n, const ctrl_state&, const std::uint32_t* inputs) override;
    std::optional<std::uint64_t> next_output_edge(std::uint64_t) const override {
        return std::nullopt; // records come only from committed stores
    }
    // No port carries a level, so the reset state implies no output.
    void power_on(output_sink&) override {}

    bool ready() const { return valid_; }
};

} // namespace kalam::ip::simctl
