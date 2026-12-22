// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : gpio_core.hpp
// Created     : 2026-11-14
// Description : GPIO functional core.
// =============================================================================
// GPIO functional core. Spec v1.2.1 section 7 (GPIO), GPIO-01, GPIO-02, TOP-03, RST-01, section 3.
// One implementation shared by the UT and LT views; it knows no time, CPU, address or neighbour.
#pragma once
#include <kalam/ip/engine.hpp>
#include <kalam/regs/bank.hpp>

#include <cstdint>
#include <optional>

namespace kalam::ip::gpio {

// Output record ports and input ports, as the views name them.
inline constexpr std::uint32_t out_port_gpio_o = 0;  // gpio_o, from OUT
inline constexpr std::uint32_t out_port_gpio_oe = 1; // gpio_oe, from OE
inline constexpr std::uint32_t in_port_gpio_i = 0;   // gpio_i, raw (unsynchronised)

class core final : public register_core {
    regs::bank bank_;
    std::uint32_t mask_;
    std::uint32_t sync1_ = 0, sync2_ = 0; // two-flop input synchroniser (TOP-03)
    bool valid_ = false;                  // false until the first reset edge
    std::uint32_t last_out_ = 0, last_oe_ = 0;
    bool outputs_published_ = false;

    void publish_outputs(output_sink&);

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
        return std::nullopt; // gpio_o and gpio_oe change only through bus writes and reset
    }
    void power_on(output_sink&) override;

    // Observation for tests and statistics. Valid only after the first reset edge.
    bool ready() const { return valid_; }
    std::uint32_t pin_mask() const { return mask_; }
    std::uint32_t gpio_o() const;
    std::uint32_t gpio_oe() const;
    std::uint32_t sync1() const { return sync1_; }
    std::uint32_t sync2() const { return sync2_; }
};

} // namespace kalam::ip::gpio
