// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : simctl_views.hpp
// Created     : 2026-11-27
// Description : Simulation control untimed and loosely timed views and host ports.
// =============================================================================
// Simulation control timing views (UT, LT) and their host ports. The views own timing and ports
// only; what a store means is in simctl_core. Neither view ends the run (contract C8): the platform
// binds the exit port and decides what an EXIT does.
#pragma once
#include <kalam/ip/simctl/simctl_core.hpp>
#include <kalam/ip/view.hpp>

#include <iosfwd>
#include <string>
#include <vector>

namespace kalam::ip::simctl {

// The simulator's console (implemented by the platform or a device). `delay` follows blocking-
// transport timing: the character is printed at sc_time_stamp() + delay, the edge of its store.
class console_if : public virtual sc_core::sc_interface {
public:
    virtual void put_char(std::uint8_t character, const sc_core::sc_time& delay) = 0;
};

// The run's end (implemented by the platform). Called once per committed EXIT store, at its
// closing edge: sc_time_stamp() + delay is that edge's time. 0 = pass, anything else = fail code.
// A store cancelled by reset never reaches it.
class exit_if : public virtual sc_core::sc_interface {
public:
    virtual void exit_request(std::uint32_t code, const sc_core::sc_time& delay) = 0;
};

// The ports and statistics both views share.
class host_ports {
public:
    sc_core::sc_port<console_if, 0, sc_core::SC_ZERO_OR_MORE_BOUND> console{"console"};
    sc_core::sc_port<exit_if, 0, sc_core::SC_ZERO_OR_MORE_BOUND> exit_out{"exit_out"};

    // False for a record on a port simctl does not have.
    bool send(const output_record&, const sc_core::sc_time& delay);
    // An EXIT nothing receives would be lost without a trace, so an unbound exit port is refused.
    void validate(std::vector<std::string>& why) const;
    void write_host_stats(std::ostream&) const;
    std::uint64_t characters() const { return characters_; }
    std::uint64_t exit_requests() const { return exit_requests_; }

private:
    std::uint64_t characters_ = 0, exit_requests_ = 0;
};

struct core_holder {
    core simctl_core;
    explicit core_holder(const regs::bank_desc& d) : simctl_core(d) {}
};

class lt final : private core_holder, public lt_view_base, public host_ports {
public:
    lt(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_core::sc_time& period);

    const core& functional_core() const { return simctl_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

class ut final : private core_holder, public ut_view_base, public host_ports {
public:
    ut(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults);

    const core& functional_core() const { return simctl_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

} // namespace kalam::ip::simctl
