// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : simctl_views.cpp
// Created     : 2026-11-27
// Description : Simulation control untimed and loosely timed views and host ports.
// =============================================================================
// Simulation control timing views. Timing and ports only: no register decode, values or effects
// here. A record reaches the host ports at its own edge time, so the last PUTC and an EXIT are
// delivered with no later access: by the view's own wake-up, or by the platform's settle.
#include <kalam/ip/simctl/simctl_views.hpp>

#include <ostream>

namespace kalam::ip::simctl {

using namespace sc_core;

namespace {
std::string no_port(const output_record& r) {
    return "simctl has no output port " + std::to_string(r.port);
}
} // namespace

// ---- host ports -----------------------------------------------------------------------------

bool host_ports::send(const output_record& r, const sc_time& delay) {
    if (r.port == out_port_putc) {
        ++characters_;
        for (int i = 0; i < console.size(); ++i)
            console[i]->put_char(static_cast<std::uint8_t>(r.value), delay);
        return true;
    }
    if (r.port == out_port_exit) {
        ++exit_requests_;
        for (int i = 0; i < exit_out.size(); ++i) exit_out[i]->exit_request(r.value, delay);
        return true;
    }
    return false;
}

void host_ports::validate(std::vector<std::string>& why) const {
    if (exit_out.size() == 0)
        why.push_back(std::string(exit_out.name()) +
                      " is unbound: an EXIT store would end nothing; bind the platform's exit "
                      "handler");
}

void host_ports::write_host_stats(std::ostream& o) const {
    o << ",\"characters\":" << characters_ << ",\"exit_requests\":" << exit_requests_;
}

// ---- LT -------------------------------------------------------------------------------------

lt::lt(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_time& period)
    : core_holder(desc), lt_view_base(name, "simctl", identity, simctl_core, frame, faults, period) {}

void lt::validate_params(std::vector<std::string>& why) const { host_ports::validate(why); }

void lt::write_ip_stats(std::ostream& o) const { host_ports::write_host_stats(o); }

void lt::deliver_to_devices(const output_record& r, const sc_time& delay) {
    if (!send(r, delay)) model_fault("unexpected-record", no_port(r));
}

// ---- UT -------------------------------------------------------------------------------------

ut::ut(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults)
    : core_holder(desc), ut_view_base(name, "simctl", identity, simctl_core, faults) {}

void ut::validate_params(std::vector<std::string>& why) const { host_ports::validate(why); }

void ut::write_ip_stats(std::ostream& o) const { host_ports::write_host_stats(o); }

void ut::deliver_to_devices(const output_record& r, const sc_time& delay) {
    if (!send(r, delay)) model_fault("unexpected-record", no_port(r));
}

} // namespace kalam::ip::simctl
