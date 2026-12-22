// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : view.hpp
// Created     : 2026-11-14
// Description : SystemC/TLM views around an IP's functional core.
// =============================================================================
// SystemC/TLM views around an IP's functional core (Kalam IP contract 3).
// A view owns the socket, timing, device ports, statistics, trace and parameters. It contains no
// register decode, value computation or side-effect logic: those live in the core and the engine.
#pragma once
#include <kalam/ip/control.hpp>
#include <kalam/ip/engine.hpp>
#include <kalam/ip/faults.hpp>

#include <cci_configuration>
#include <systemc>
#include <tlm>
#include <tlm_utils/simple_target_socket.h>

#include <cstdint>
#include <iosfwd>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace kalam {

// Typed per-transaction status (contract 3, C8'). The initiator attaches it; each IP fills it,
// so an error cannot be lost if a report action is set to ignore.
class access_status : public tlm::tlm_extension<access_status> {
public:
    enum class category : std::uint8_t {
        ok, hole, undefined, blocked, initiator_contract, model_fault
    };
    category result = category::ok;
    std::string code;
    std::string question;

    tlm::tlm_extension_base* clone() const override { return new access_status(*this); }
    void copy_from(const tlm::tlm_extension_base& other) override {
        *this = static_cast<const access_status&>(other);
    }
};

} // namespace kalam

namespace kalam::ip {

// Metadata recorded on every parameter (contract C5.4).
struct param_meta {
    const char* klass;        // spec | structural | behavioral | sim
    const char* spec_ref;     // a requirement ID, or "VP"
    const char* rungs;        // e.g. "ut,lt"
    const char* rtl;          // mirrored | model-only
    const char* soc_effect;   // one line, reused by the datasheet
    const char* allowed;      // human-readable allowed set
};

template <typename T>
void describe_param(cci::cci_param<T>& p, const param_meta& m) {
    p.add_metadata("class", cci::cci_value(std::string(m.klass)));
    p.add_metadata("spec_ref", cci::cci_value(std::string(m.spec_ref)));
    p.add_metadata("rungs", cci::cci_value(std::string(m.rungs)));
    p.add_metadata("rtl", cci::cci_value(std::string(m.rtl)));
    p.add_metadata("soc_effect", cci::cci_value(std::string(m.soc_effect)));
    p.add_metadata("allowed", cci::cci_value(std::string(m.allowed)));
}

// The chip configuration this run was generated for (contract C6, agreement A7). The platform
// supplies it from the generated artifacts; an IP never derives or invents it.
struct config_identity {
    std::string label;         // the generated label, e.g. "Kalam v1.2.1"
    std::string config_sha256; // full SHA-256 of the canonical configuration, 64 lowercase hex
    bool variant = false;      // false only for the specification-default configuration
    bool well_formed() const;
    // "spec-default", "variant <first 8 hex of config_sha256>", or "unidentified" if malformed.
    std::string config_field() const;
};

// Common view: target socket, payload mapping, diagnostics, statistics and the sim parameters.
class view_base : public sc_core::sc_module, protected engine_observer {
public:
    tlm_utils::simple_target_socket<view_base, 32> socket;

    // `rung` is this view's abstraction; `ip` the IP kind for reports.
    view_base(sc_core::sc_module_name name, const char* ip, const char* rung,
              const config_identity& identity, clocked_core& core, const control_frame& frame,
              fault_sink& faults, std::uint64_t period_ticks);

    cci::cci_param<std::string> abstraction;
    cci::cci_param<bool> trace_tx;

    const char* rung() const { return rung_; }
    const char* ip_kind() const { return ip_; }
    const engine& eng() const { return engine_; }
    const config_identity& identity() const { return identity_; }
    // Test access for fault injection (contract 3, R8' rows i, j and k). Not for platforms.
    engine& engine_for_test() { return engine_; }
    // Configuration refusals, collected once at end of elaboration, when every parameter value is
    // final; the parameters are then locked (C5.5). The platform stops if any exist.
    const std::vector<std::string>& refusals() const { return refusals_; }
    // Deviations that fired in this run, in first-fired order.
    const std::vector<std::string>& deviations() const { return deviations_; }
    // The platform chooses where transaction trace lines go (none by default).
    void set_trace_stream(std::ostream* s) { trace_ = s; }
    // One JSON object for this instance (contract C9).
    void write_stats(std::ostream&) const;
    // Configuration dump (contract C9): one line per parameter with its full name, value, class,
    // default and whether it changed. The platform adds the source (default, toml or cli), which
    // only it knows. Also reported at end of elaboration as kalam/ip/<ip>/config, SC_INFO.
    std::vector<std::string> config_lines() const;
    // Records delivered to devices, in delivery order, with the time each one carries.
    struct delivered { output_record record; sc_core::sc_time at; };
    const std::vector<delivered>& delivery_log() const { return log_; }

protected:
    engine engine_;
    fault_sink& faults_;

    void refuse_config(const std::string& param, const std::string& value,
                       const std::string& allowed, const char* klass, const std::string& reason);
    void refuse_config(const std::string& message);
    // Every parameter of this instance: dumped, validated and locked at end of elaboration.
    void own_param(cci::cci_param_untyped& p) { params_.push_back(&p); }
    // The IP's own parameter checks: append one refusal message per unsupported value.
    virtual void validate_params(std::vector<std::string>& why) const { (void)why; }
    // IP-specific statistics (contract C9), written into the "stats" object after the common
    // ones, as `,"name":value` pairs. None by default.
    virtual void write_ip_stats(std::ostream&) const {}
    void end_of_elaboration() override;
    void deviation(const std::string& id, const std::string& detail);
    void model_fault(const char* code, const std::string& detail);

    // Rung timing: the cycle an access belongs to, and the time a record carries.
    virtual std::uint64_t access_cycle(const sc_core::sc_time& delay) const = 0;
    // One normal access after payload checks: the KSB path, with K2 admission, by default. A port
    // outside KSB (the IMEM fetch port, MEM-01) replaces it.
    virtual access_result bus_access(bool is_read, std::uint32_t offset, unsigned length,
                                     std::uint8_t enables, std::uint32_t wdata,
                                     std::uint64_t cycle);
    // Called once per normal access with its result, before after_access(). A view uses it only
    // for deviation triggers and statistics; it never changes the result.
    virtual void observe_access(bool /*is_read*/, const access_result&) {}
    virtual void after_access() {}
    // The IP's device ports: deliver one record at `at` (= now + delay).
    virtual void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) = 0;
    // The delay that makes a record arrive at its edge time; false if that time has passed.
    virtual bool record_delay(const output_record&, sc_core::sc_time& delay) = 0;
    virtual std::string time_label(const sc_core::sc_time& delay) const = 0;

    // engine_observer
    void deliver(const output_record&) override;
    void diagnostic(severity, const char* code, const std::string& message) override;

private:
    const char* ip_;
    const char* rung_;
    config_identity identity_;
    std::vector<std::string> refusals_;
    std::vector<std::string> deviations_;
    std::set<std::string> fired_;
    std::ostream* trace_ = nullptr;
    std::vector<delivered> log_;
    std::vector<cci::cci_param_untyped*> params_;

    void b_transport(tlm::tlm_generic_payload&, sc_core::sc_time&);
    unsigned int transport_dbg(tlm::tlm_generic_payload&);
    void trace_line(const tlm::tlm_generic_payload&, const sc_core::sc_time&, std::uint64_t cycle,
                    const access_result&);
};

// Loosely timed view: time-stamped access cycles, immutable output records delivered with their
// edge time, and one re-armed wake-up per view (contract 3, O1-O3).
class lt_view_base : public view_base {
public:
    lt_view_base(sc_core::sc_module_name name, const char* ip, const config_identity& identity,
                 clocked_core& core, const control_frame& frame, fault_sink& faults,
                 const sc_core::sc_time& period);

    // The platform calls this at quantum synchronisation, pause, EXIT and end of simulation.
    void settle(const sc_core::sc_time& t);
    void settle() { settle(sc_core::sc_time_stamp()); }
    const sc_core::sc_time& period() const { return period_; }
    std::uint64_t cycle_of(const sc_core::sc_time& t) const { return t.value() / period_.value(); }
    sc_core::sc_time edge_time(std::uint64_t k) const {
        return sc_core::sc_time::from_value(k * period_.value());
    }

protected:
    void record_device_input(std::uint32_t port, const sc_core::sc_time& delay,
                             std::uint32_t value);
    std::uint64_t access_cycle(const sc_core::sc_time& delay) const override;
    void after_access() override { rearm(); }
    // Called after every settle: the platform's, a wake-up's and a view's own. A view checks here
    // what the edges just applied must show, so a final settle reports it with no later access.
    virtual void after_settle() {}
    bool record_delay(const output_record&, sc_core::sc_time& delay) override;
    std::string time_label(const sc_core::sc_time& delay) const override;

    void start_of_simulation() override;

private:
    sc_core::sc_time period_;
    sc_core::sc_event wake_;
    void on_wake();
    void rearm();
};

// Untimed view: no time passes. Each access is cycle s and is consumed at edge s+1 before
// b_transport returns. Reset and boot_hold are platform calls, applied at the next step.
struct ut_frame_holder {
    scripted_control ut_frame{ctrl_state{true, false, false}, 0};
};

class ut_view_base : private ut_frame_holder, public view_base {
public:
    ut_view_base(sc_core::sc_module_name name, const char* ip, const config_identity& identity,
                 clocked_core& core, fault_sink& faults);

    void reset();                  // one reset edge, then released
    void set_boot_hold(bool held); // held: applied and still asserted after the call
    std::uint64_t step() const { return step_; }
    // Control changes the view keeps. Bounded, whatever the length of the run.
    std::size_t control_changes() const { return ut_frame.changes(); }

protected:
    // n instructions retire (agreement A5): n steps whose control snapshot carries the retirement
    // intent, then one more step so every one of them has reached its edge. Retirement before the
    // first reset or while boot_hold is applied is a platform defect: a model fault.
    void advance_retiring(std::uint64_t n);
    // Record an input and step `settle_edges` idle edges, so internal input latency is invisible.
    void record_device_input(std::uint32_t port, std::uint32_t value, unsigned settle_edges);
    std::uint64_t access_cycle(const sc_core::sc_time&) const override { return step_; }
    void after_access() override;
    bool record_delay(const output_record&, sc_core::sc_time& delay) override {
        delay = sc_core::SC_ZERO_TIME;
        return true;
    }
    std::string time_label(const sc_core::sc_time&) const override;
    void end_of_elaboration() override;

private:
    std::uint64_t step_ = 0;
    bool held_ = false;
    void advance_steps(std::uint64_t n);
};

} // namespace kalam::ip
