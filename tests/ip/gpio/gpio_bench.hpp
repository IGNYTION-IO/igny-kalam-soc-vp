// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : gpio_bench.hpp
// Created     : 2026-11-14
// Description : Shared SystemC test pieces for the GPIO views.
// =============================================================================
// Shared SystemC test pieces for the GPIO views: a pin device, plus the common bus initiator.
#pragma once
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/gpio/gpio_views.hpp>

#include <tuple>
#include <vector>

namespace kalam::test {

using namespace sc_core;
using namespace kalam::ip;

// A device on the GPIO pins: logs what it sees, with the time it takes effect.
struct pin_log final : gpio::pins_out_if {
    using entry = std::tuple<sc_time, std::uint32_t, std::uint32_t>; // time, port, value
    std::vector<entry> seen;
    void gpio_o(std::uint32_t v, const sc_time& d) override {
        seen.emplace_back(sc_time_stamp() + d, gpio::out_port_gpio_o, v);
    }
    void gpio_oe(std::uint32_t v, const sc_time& d) override {
        seen.emplace_back(sc_time_stamp() + d, gpio::out_port_gpio_oe, v);
    }
    std::vector<std::pair<sc_time, std::uint32_t>> out() const {
        std::vector<std::pair<sc_time, std::uint32_t>> v;
        for (const auto& [t, p, x] : seen)
            if (p == gpio::out_port_gpio_o) v.emplace_back(t, x);
        return v;
    }
};

using out_seq = std::vector<std::pair<sc_time, std::uint32_t>>;

} // namespace kalam::test
