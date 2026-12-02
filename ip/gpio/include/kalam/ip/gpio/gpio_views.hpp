// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : gpio_views.hpp
// Created     : 2026-11-14
// Description : GPIO untimed and loosely timed views and device ports.
// =============================================================================
// GPIO timing views (UT, LT) and transaction-level device ports. The views own timing and ports
// only; the function is in gpio_core.
#pragma once
#include <kalam/ip/gpio/gpio_core.hpp>
#include <kalam/ip/view.hpp>

#include <memory>
#include <string>

namespace kalam::ip::gpio {

// Pins as transactions (UT/LT). A value is the pin vector, bit i = pin i. `delay` follows
// blocking-transport timing: the value takes effect at sc_time_stamp() + delay.
class pins_out_if : public virtual sc_core::sc_interface { // implemented by devices
public:
    virtual void gpio_o(std::uint32_t value, const sc_core::sc_time& delay) = 0;
    virtual void gpio_oe(std::uint32_t value, const sc_core::sc_time& delay) = 0;
};

class pins_in_if : public virtual sc_core::sc_interface { // implemented by the GPIO views
public:
    virtual void gpio_i(std::uint32_t value, const sc_core::sc_time& delay) = 0;
};

// The GPIO's own parameters, shared by both views.
struct params {
    cci::cci_param<unsigned> gpio_width;
    cci::cci_param<unsigned> input_sync_stages;
    explicit params(const regs::bank_desc& desc);
    // Appends one refusal per invalid value; returns true when all are valid.
    bool validate(const core& c, std::vector<std::string>& why) const;
};

struct core_holder {
    core gpio_core;
    explicit core_holder(const regs::bank_desc& d) : gpio_core(d) {}
};

class lt final : private core_holder, public lt_view_base, public pins_in_if {
public:
    sc_core::sc_port<pins_out_if, 0, sc_core::SC_ZERO_OR_MORE_BOUND> pins_out;
    sc_core::sc_export<pins_in_if> pins_in;
    params gpio_params;

    lt(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_core::sc_time& period);

    void gpio_i(std::uint32_t value, const sc_core::sc_time& delay) override;
    const core& functional_core() const { return gpio_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

class ut final : private core_holder, public ut_view_base, public pins_in_if {
public:
    sc_core::sc_port<pins_out_if, 0, sc_core::SC_ZERO_OR_MORE_BOUND> pins_out;
    sc_core::sc_export<pins_in_if> pins_in;
    params gpio_params;

    ut(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults);

    void gpio_i(std::uint32_t value, const sc_core::sc_time& delay) override;
    const core& functional_core() const { return gpio_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

} // namespace kalam::ip::gpio
