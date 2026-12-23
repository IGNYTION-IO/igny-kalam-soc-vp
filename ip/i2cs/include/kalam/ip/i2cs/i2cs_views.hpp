// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2cs_views.hpp
// Created     : 2026-12-01
// Description : I2C slave UT and LT timing views.
// =============================================================================
// I2C slave timing views (UT, LT). The slave is one device on an I2C master's transaction-level
// bus: each command the master makes arrives as one call with the master's bit timing. A view
// turns the call into the master's line drive on the clock (the core's inputs) and answers the
// master with what the slave drives on SDA when the master samples it, from a copy of the core's
// bus logic. The views own timing, ports, parameters and deviations only; the function is in
// i2cs_core.
#pragma once
#include <kalam/ip/i2cm/i2c_bus.hpp>
#include <kalam/ip/i2cs/i2cs_core.hpp>
#include <kalam/ip/view.hpp>

#include <iosfwd>
#include <string>
#include <vector>

namespace kalam::ip::i2cs {

// The I2C slave's own parameters, shared by both views.
struct params {
    cci::cci_param<unsigned> address_reset;
    cci::cci_param<bool> external_write_wins;
    cci::cci_param<bool> clock_stretch;
    cci::cci_param<unsigned> synchronizer_stages;
    // `generated_address_reset`: ADDR's reset value in the generated bank, from the core.
    explicit params(unsigned generated_address_reset);
    // Appends one refusal per unsupported value; returns true when all are supported.
    bool validate(std::vector<std::string>& why) const;

private:
    unsigned generated_address_reset_;
};

struct core_holder {
    core i2cs_core;
    explicit core_holder(const regs::bank_desc& d) : i2cs_core(d) {}
};

// The bus side of both views: what the master's calls become. `drive_lines` places the master's
// drive on the core's inputs for one command; the view's rung decides how.
class bus_device : public i2cm::i2c_device_if {
public:
    sc_core::sc_export<i2cm::i2c_device_if> i2c{"i2c"};

    // i2c_device_if
    sc_core::sc_time start(const sc_core::sc_time& delay, const i2cm::bus_timing&) override;
    sc_core::sc_time stop(const sc_core::sc_time& delay, const i2cm::bus_timing&) override;
    i2cm::write_reply write(std::uint8_t byte, const sc_core::sc_time& delay,
                            const i2cm::bus_timing&) override;
    i2cm::read_reply read(bool master_nack, const sc_core::sc_time& delay,
                          const i2cm::bus_timing&) override;
    void release(const sc_core::sc_time& delay) override;

    std::uint64_t commands() const { return commands_; }

protected:
    explicit bus_device(const core& c) : core_(c) {}
    // The command's first edge, with every earlier edge applied; false when the call cannot be
    // placed on the clock (the view has reported why).
    virtual bool begin(const sc_core::sc_time& delay, const i2cm::bus_timing&,
                       std::uint64_t& first) = 0;
    // Make the master's drive the core's input, from the command's first edge to its end. `scl`
    // and `sda` are the drive before the command.
    virtual void drive_lines(const schedule&, bool scl, bool sda) = 0;
    // The answer the master gets to a WRITE (its ACK) or a READ (its 8 bits), made when the command
    // starts: the slave's SDA drive in each of the cycles `samples`, each used `sync` + 1 edges later.
    virtual void answered(const bus_command&, const core::prediction&,
                          const std::vector<std::uint64_t>& samples, std::uint32_t sync) = 0;
    // Both lines go high at now + delay, and nothing of the last command's drive follows.
    virtual void raise_lines(const sc_core::sc_time& delay) = 0;
    virtual std::uint64_t applied() const = 0;
    // The resets published so far, if edges after the call's can have their own.
    virtual const control_frame* controls() const = 0;

private:
    const core& core_;
    bool scl_ = true, sda_ = true; // the master's drive after its last command; released at first
    std::uint64_t commands_ = 0;
    // One command: its drive, and the slave's SDA drive at each of the master's samples.
    std::vector<bool> run(const bus_command&, const sc_core::sc_time& delay,
                          const i2cm::bus_timing&);
};

// LT: each command's line changes land on the clock edges of the master's quarter protocol, from
// the edge the master starts it on. Exact to the clock, except where another device stretches SCL
// during a command (the datasheet). A command is answered whole when it starts; each bit of the
// answer is then compared with what the slave drove when the master sampled it, and a difference is
// a model fault.
class lt final : private core_holder, public lt_view_base, public bus_device {
public:
    params i2cs_params;

    lt(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_core::sc_time& period);

    const core& functional_core() const { return i2cs_core; }

private:
    const control_frame& frame_;
    answer_check answers_;
    std::uint64_t mismatches_ = 0;
    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
    void after_access() override;
    void after_settle() override;
    bool begin(const sc_core::sc_time& delay, const i2cm::bus_timing&,
               std::uint64_t& first) override;
    void drive_lines(const schedule&, bool scl, bool sda) override;
    void answered(const bus_command&, const core::prediction&,
                  const std::vector<std::uint64_t>& samples, std::uint32_t sync) override;
    void raise_lines(const sc_core::sc_time& delay) override;
    std::uint64_t applied() const override { return eng().applied(); }
    const control_frame* controls() const override { return &frame_; }
    void check_answers();
};

// UT: no time passes. Each command runs within the master's call over its clocks, as UT steps of
// this view, so the registers hold its result when the call returns.
class ut final : private core_holder, public ut_view_base, public bus_device {
public:
    params i2cs_params;

    ut(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults);

    const core& functional_core() const { return i2cs_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
    bool begin(const sc_core::sc_time& delay, const i2cm::bus_timing&,
               std::uint64_t& first) override;
    void drive_lines(const schedule&, bool scl, bool sda) override;
    // The command runs to its end within the call: nothing can change the answer.
    void answered(const bus_command&, const core::prediction&,
                  const std::vector<std::uint64_t>&, std::uint32_t) override {}
    void raise_lines(const sc_core::sc_time& delay) override;
    std::uint64_t applied() const override { return eng().applied(); }
    const control_frame* controls() const override { return nullptr; }
};

} // namespace kalam::ip::i2cs
