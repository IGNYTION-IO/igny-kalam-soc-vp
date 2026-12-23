// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2cm_views.hpp
// Created     : 2026-11-27
// Description : I2C master UT and LT timing views.
// =============================================================================
// I2C master timing views (UT, LT) and their transaction-level bus port. The views own timing,
// ports, parameters and deviations only; the function is in i2cm_core.
#pragma once
#include <kalam/ip/i2cm/i2c_bus.hpp>
#include <kalam/ip/i2cm/i2cm_core.hpp>
#include <kalam/ip/view.hpp>

#include <iosfwd>
#include <string>
#include <vector>

namespace kalam::ip::i2cm {

// The I2C master's own parameters, shared by both views.
struct params {
    cci::cci_param<unsigned> presc_reset;
    cci::cci_param<bool> clock_stretch;
    explicit params(const regs::bank_desc& desc);
    // Appends one refusal per unsupported value; returns true when all are supported.
    bool validate(std::vector<std::string>& why) const;

private:
    unsigned generated_presc_reset_;
};

// The bus: every device on it binds this one port. The lines are wired-AND, so the views combine
// the devices' answers; with no device bound, a write is not acknowledged and a read returns 0xFF.
class bus_port {
public:
    sc_core::sc_port<i2c_device_if, 0, sc_core::SC_ZERO_OR_MORE_BOUND> bus{"bus"};

    std::uint64_t saturated_stretches() const { return saturated_; }

protected:
    // Deliver one command record to every device and return the combined reply. `period` turns
    // each stretched bit into the clocks it adds (I2CM-07); a zero period ignores stretches.
    // `presc` is the command's PRESC and `scl_high` whether it found SCL high: with `period` as the
    // clock they give every device its bit timing (bus_timing). Returns false for a record this IP
    // never emits.
    bool send(const output_record& r, const sc_core::sc_time& delay,
              const sc_core::sc_time& period, std::uint32_t presc, bool scl_high,
              reply& combined);
    // A reset edge let go of the bus: every device is told, at now + delay. Returns false for a
    // record that is not that one.
    bool let_go(const output_record&, const sc_core::sc_time& delay);
    void write_port_stats(std::ostream&) const;

private:
    std::uint64_t saturated_ = 0;
};

struct core_holder {
    core i2cm_core;
    explicit core_holder(const regs::bank_desc& d) : i2cm_core(d) {}
};

// LT: a command lasts its I2CM-07 clocks of the configured period from the edge after the CMD
// store: its periods of 4 x (PRESC + 1) clocks, and in each bit the clocks quarter 2 waits for the
// third edge after SCL is high. The devices answer a byte when it starts.
class lt final : private core_holder, public lt_view_base, public bus_port {
public:
    params i2cm_params;

    lt(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_core::sc_time& period);

    const core& functional_core() const { return i2cm_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

// UT: no time passes, so a command completes within its CMD store and BUSY is never observed
// (deviation UT-COMMAND-INSTANT).
class ut final : private core_holder, public ut_view_base, public bus_port {
public:
    params i2cm_params;

    ut(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults);

    const core& functional_core() const { return i2cm_core; }

private:
    bool pending_ = false; // a command started in this access; its reply is not yet recorded
    std::uint32_t pending_reply_ = 0;
    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
    void after_access() override;
};

} // namespace kalam::ip::i2cm
