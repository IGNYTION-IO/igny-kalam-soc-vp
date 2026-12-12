// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : board.hpp
// Created     : 2026-12-11
// Description : Demo board with eight LEDs or push buttons on GPIO.
// =============================================================================
#pragma once

#include <kalam/ip/gpio/gpio_views.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <stdexcept>
#include <vector>

namespace kalam::devices {

struct button_press {
    std::uint64_t cycle;
    unsigned pin;
};

inline constexpr unsigned board_pins = 8;
inline constexpr std::uint64_t default_hold_cycles = 20000;

class board final : public sc_core::sc_module, public ip::gpio::pins_out_if {
public:
    using gpio_sink = std::function<void(std::uint64_t, std::uint8_t, std::uint8_t)>;
    using press_sink = std::function<void(button_press)>;

    sc_core::sc_port<ip::gpio::pins_in_if> pins_in{"pins_in"};

    board(sc_core::sc_module_name name, bool timed, sc_core::sc_time period,
          gpio_sink gpio, press_sink press)
        : sc_module(name), timed_(timed), period_(period), gpio_(std::move(gpio)), press_(std::move(press)) {
        ip::describe_param(hold_cycles_, {"sim", "Demo board", "ut,lt", "model-only",
                                         "button pulse duration in cycles or UT steps", "positive"});
    }

    void schedule(button_press press) {
        if (press.pin >= board_pins || press.cycle > max_start())
            throw std::invalid_argument("button press is out of range");
        pending_presses_.emplace(press.cycle, press.pin);
    }

    void gpio_o(std::uint32_t value, const sc_core::sc_time& delay) override {
        pending_pins_.emplace(change_cycle(delay), pin_change{false, static_cast<std::uint8_t>(value)});
    }

    void gpio_oe(std::uint32_t value, const sc_core::sc_time& delay) override {
        pending_pins_.emplace(change_cycle(delay), pin_change{true, static_cast<std::uint8_t>(value)});
    }

    // Publication starts the cycle before its bus access. The previous closing edge has
    // delivered any OUT/OE changes. A pulse expires before another can start at this cycle.
    void start_cycle(std::uint64_t cycle) {
        closing_edge_ = cycle + 1;
        std::vector<button_press> applied_now;
        auto end = pending_presses_.upper_bound(cycle);
        for (auto it = pending_presses_.begin(); it != end; ++it) {
            const auto pin = it->second;
            if (oe_ & (1u << pin)) continue;
            release_[pin] = cycle + hold_cycles_.get_value();
            applied_now.push_back({cycle, pin});
        }
        pending_presses_.erase(pending_presses_.begin(), end);

        std::uint8_t input = 0;
        for (unsigned pin = 0; pin < board_pins; ++pin)
            if (cycle < release_[pin] && !(oe_ & (1u << pin))) input |= 1u << pin;
        if (input != input_) {
            pins_in->gpio_i(input, sc_core::SC_ZERO_TIME);
            input_ = input;
        }
        for (const auto press : applied_now) {
            applied_.push_back(press);
            press_(press);
        }
    }

    void settle(std::uint64_t edge) {
        while (!pending_pins_.empty() && pending_pins_.begin()->first <= edge) {
            const auto cycle = pending_pins_.begin()->first;
            const auto end = pending_pins_.upper_bound(cycle);
            const auto before_out = out_, before_oe = oe_;
            for (auto it = pending_pins_.begin(); it != end; ++it) {
                const auto change = it->second;
                (change.enable ? oe_ : out_) = change.value;
            }
            pending_pins_.erase(pending_pins_.begin(), end);
            if (out_ != before_out || oe_ != before_oe) gpio_(cycle, out_, oe_);
        }
    }

    const std::vector<button_press>& applied() const { return applied_; }

protected:
    void end_of_elaboration() override {
        if (!hold_cycles_.get_value()) throw std::invalid_argument("board0.hold_cycles must be positive");
        hold_cycles_.lock();
    }

private:
    struct pin_change {
        bool enable;
        std::uint8_t value;
    };

    std::uint64_t max_start() const {
        return std::numeric_limits<std::uint64_t>::max() - hold_cycles_.get_value();
    }

    std::uint64_t change_cycle(const sc_core::sc_time& delay) const {
        if (!timed_) return closing_edge_;
        return (sc_core::sc_time_stamp() + delay).value() / period_.value();
    }

    cci::cci_param<cci::uint64> hold_cycles_{"hold_cycles", default_hold_cycles};
    bool timed_;
    sc_core::sc_time period_;
    gpio_sink gpio_;
    press_sink press_;
    std::multimap<std::uint64_t, pin_change> pending_pins_;
    std::multimap<std::uint64_t, unsigned> pending_presses_;
    std::array<std::uint64_t, board_pins> release_{};
    std::vector<button_press> applied_;
    std::uint64_t closing_edge_ = 0;
    std::uint8_t out_ = 0, oe_ = 0, input_ = 0;
};

} // namespace kalam::devices
