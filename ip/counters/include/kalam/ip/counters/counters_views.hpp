// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : counters_views.hpp
// Created     : 2026-11-14
// Description : Counters untimed and loosely timed views.
// =============================================================================
// Counters timing views (UT, LT). The views own timing, parameters and deviations only; the
// function is in counters_core. The counters have no device port: retirement arrives in the
// shared control frame (LT) or as a platform call (UT).
#pragma once
#include <kalam/ip/counters/counters_core.hpp>
#include <kalam/ip/view.hpp>

#include <string>
#include <vector>

namespace kalam::ip::counters {

// The counters' own parameters, shared by both views.
struct params {
    cci::cci_param<bool> high_half_latch;
    params();
    // Appends one refusal per invalid value; returns true when all are valid.
    bool validate(std::vector<std::string>& why) const;
};

struct core_holder {
    core counters_core;
    core_holder(const regs::bank_desc& d, cycle_source s) : counters_core(d, s) {}
};

// LT: CYCLE counts every clock out of reset and boot_hold (CNT-01), INSTRET each retirement
// published in ctrl(c).retire (CNT-02).
class lt final : private core_holder, public lt_view_base {
public:
    params counters_params;

    lt(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_core::sc_time& period);

    const core& functional_core() const { return counters_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

// UT: no clock exists, so CYCLE counts retired instructions (deviation UT-CYCLE-IS-INSTRET,
// reported at the first CYCLE read). The platform reports retirements with retired(n).
class ut final : private core_holder, public ut_view_base {
public:
    params counters_params;

    ut(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults);

    // n instructions retired since the last call (agreement A5).
    void retired(std::uint64_t n) { advance_retiring(n); }
    const core& functional_core() const { return counters_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void observe_access(bool is_read, const access_result&) override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

} // namespace kalam::ip::counters
