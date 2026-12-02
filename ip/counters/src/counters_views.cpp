// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : counters_views.cpp
// Created     : 2026-11-14
// Description : Counters untimed and loosely timed views.
// =============================================================================
// Counters timing views. Timing, parameters and deviations only: no register decode, values or
// effects here.
#include <kalam/ip/counters/counters_views.hpp>

namespace kalam::ip::counters {

using namespace sc_core;

params::params() : high_half_latch("high_half_latch", true) {
    describe_param(high_half_latch,
                   {"behavioral", "CNT-03, CNT-06", "ut,lt", "mirrored",
                    "Reading _LO latches the high half, so _LO then _HI is one 64-bit value",
                    "true (no other behaviour has a defined meaning)"});
}

bool params::validate(std::vector<std::string>& why) const {
    if (high_half_latch.get_value()) return true;
    why.push_back(high_half_latch.name() +
                  std::string(" = false refused (class behavioral, allowed true): without the "
                              "latch no consistent 64-bit read is defined (CNT-03)"));
    return false;
}

// ---- LT -------------------------------------------------------------------------------------

lt::lt(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_time& period)
    : core_holder(desc, cycle_source::every_clock),
      lt_view_base(name, "counters", identity, counters_core, frame, faults, period) {
    own_param(counters_params.high_half_latch);
}

void lt::validate_params(std::vector<std::string>& why) const { counters_params.validate(why); }

void lt::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record",
                "the counters drive no output, yet port " + std::to_string(r.port) + " changed");
}

// ---- UT -------------------------------------------------------------------------------------

ut::ut(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults)
    : core_holder(desc, cycle_source::retired_only),
      ut_view_base(name, "counters", identity, counters_core, faults) {
    own_param(counters_params.high_half_latch);
}

void ut::validate_params(std::vector<std::string>& why) const { counters_params.validate(why); }

void ut::observe_access(bool is_read, const access_result& r) {
    if (is_read && r.outcome == access_outcome::ok && counters_core.is_cycle_register(r.id))
        deviation("UT-CYCLE-IS-INSTRET",
                  "UT has no clock: CYCLE counts retired instructions, so halted and stalled "
                  "clocks are not counted (CNT-01)");
}

void ut::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record",
                "the counters drive no output, yet port " + std::to_string(r.port) + " changed");
}

} // namespace kalam::ip::counters
