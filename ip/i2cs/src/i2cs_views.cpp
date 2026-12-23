// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2cs_views.cpp
// Created     : 2026-12-01
// Description : I2C slave UT and LT timing views.
// =============================================================================
// I2C slave timing views. Timing, ports and parameters only: no register decode, values or
// effects here.
#include <kalam/ip/i2cs/i2cs_views.hpp>

#include <ostream>

namespace kalam::ip::i2cs {

using namespace sc_core;

namespace {
// The one edge of the slave that I2CS-09 does not name. Both rungs declare it from construction.
const char* const read_pointer_id = "PROVISIONAL-I2C-SLAVE-READ-POINTER";
const char* const read_pointer_text =
    "section 9 advances the pointer after each data byte, and I2CS-09 names the edge for a byte the "
    "master writes but not for one it reads. Until that is clarified the slave follows the reference "
    "RTL (kit v1.3.0): after a byte it sent, the pointer advances on the edge that acts on the SCL "
    "fall ending the master's ACK or NACK, so a START or STOP made before that fall leaves it as it "
    "was";
} // namespace

params::params(unsigned generated_address_reset)
    : address_reset("address_reset", generated_address_reset),
      external_write_wins("external_write_wins", true), clock_stretch("clock_stretch", false),
      synchronizer_stages("synchronizer_stages", 2),
      generated_address_reset_(generated_address_reset) {
    describe_param(address_reset,
                   {"behavioral", "SPEC:9 (ADDR reset)", "ut,lt", "mirrored",
                    "The slave's I2C address after reset, before firmware writes ADDR",
                    "the generated reset value, 66 = 0x42 (another value needs a reviewed variant "
                    "contract)"});
    describe_param(external_write_wins,
                   {"behavioral", "I2CS-04", "ut,lt", "mirrored",
                    "Which write a register keeps when the external master and the core write it "
                    "on the same edge",
                    "true (false needs a reviewed variant contract)"});
    describe_param(clock_stretch,
                   {"behavioral", "I2CS-03", "ut,lt", "mirrored",
                    "Whether the slave holds SCL low",
                    "false (true needs a reviewed variant contract)"});
    describe_param(synchronizer_stages,
                   {"behavioral", "TOP-03", "ut,lt", "mirrored",
                    "Flops each I2C line passes before the slave uses it, so when the slave acts",
                    "2 (another value needs a reviewed variant contract)"});
}

bool params::validate(std::vector<std::string>& why) const {
    const std::size_t before = why.size();
    auto refuse = [&why](const std::string& name, const std::string& value,
                         const std::string& allowed, const std::string& reason) {
        why.push_back(name + " = " + value + " refused (class behavioral, allowed " + allowed +
                      "): " + reason);
    };
    if (address_reset.get_value() != generated_address_reset_)
        refuse(address_reset.name(), std::to_string(address_reset.get_value()),
               std::to_string(generated_address_reset_),
               "another reset address needs a reviewed variant contract");
    if (!external_write_wins.get_value())
        refuse(external_write_wins.name(), "false", "true",
               "I2CS-04 requires the external master's write to win, and no variant without it "
               "has a reviewed contract");
    if (clock_stretch.get_value())
        refuse(clock_stretch.name(), "true", "false",
               "I2CS-03 forbids the slave to stretch the clock, and no variant with it has a "
               "reviewed contract");
    if (synchronizer_stages.get_value() != 2)
        refuse(synchronizer_stages.name(), std::to_string(synchronizer_stages.get_value()), "2",
               "TOP-03 requires a 2-flop synchroniser, and no other depth has a reviewed "
               "variant contract");
    return why.size() == before;
}

// ---- the bus side ---------------------------------------------------------------------------

sc_time bus_device::start(const sc_time& delay, const i2cm::bus_timing& t) {
    run({bus_op::start, 0, false}, delay, t);
    return SC_ZERO_TIME; // I2CS-03: the slave never stretches
}

sc_time bus_device::stop(const sc_time& delay, const i2cm::bus_timing& t) {
    run({bus_op::stop, 0, false}, delay, t);
    return SC_ZERO_TIME;
}

i2cm::write_reply bus_device::write(std::uint8_t byte, const sc_time& delay,
                                    const i2cm::bus_timing& t) {
    i2cm::write_reply r; // I2CS-03: the slave never stretches, so every stretch is zero
    const auto oe = run({bus_op::write, byte, false}, delay, t);
    r.ack = oe.size() == 1 && oe[0]; // the slave pulls SDA low in the ACK bit
    return r;
}

i2cm::read_reply bus_device::read(bool master_nack, const sc_time& delay,
                                  const i2cm::bus_timing& t) {
    i2cm::read_reply r; // released SDA reads 1
    const auto oe = run({bus_op::read, 0, master_nack}, delay, t);
    if (oe.size() == 8) {
        r.data = 0;
        for (unsigned b = 0; b < 8; ++b)
            if (!oe[b]) r.data = std::uint8_t(r.data | (0x80u >> b));
    }
    return r;
}

void bus_device::release(const sc_time& delay) {
    raise_lines(delay);
    scl_ = sda_ = true;
}

std::vector<bool> bus_device::run(const bus_command& c, const sc_time& delay,
                                  const i2cm::bus_timing& t) {
    ++commands_;
    std::uint64_t first = 0;
    if (!begin(delay, t, first)) return {};
    const schedule s =
        master_schedule(c, {t.quarter, t.q1_wait, t.sync, t.scl_high}, first, scl_, sda_);
    // The answer: what the slave drives when the master samples, from the state at `first` and the
    // resets known now.
    const std::uint64_t from = applied();
    const core::prediction p =
        core_.predict(from, scl_, sda_, s.drives, s.samples, controls());
    if (!s.samples.empty()) answered(c, p, s.samples, t.sync);
    drive_lines(s, scl_, sda_);
    if (!s.drives.empty()) {
        scl_ = s.drives.back().scl;
        sda_ = s.drives.back().sda;
    }
    return p.sda_oe;
}

namespace {
void write_core_stats(std::ostream& o, const counts& c, std::uint64_t commands) {
    o << ",\"bus_commands\":" << commands << ",\"starts\":" << c.starts << ",\"stops\":" << c.stops
      << ",\"address_matches\":" << c.address_matches
      << ",\"other_addresses\":" << c.other_addresses << ",\"pointer_bytes\":" << c.pointer_bytes
      << ",\"bytes_written\":" << c.bytes_written << ",\"bytes_sent\":" << c.bytes_sent
      << ",\"master_nacks\":" << c.master_nacks << ",\"discarded_bytes\":" << c.discarded_bytes
      << ",\"external_write_wins\":" << c.external_write_wins
      << ",\"master_wrote_set_wins\":" << c.master_wrote_set_wins;
}
} // namespace

// ---- LT -------------------------------------------------------------------------------------

lt::lt(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_time& period)
    : core_holder(desc), lt_view_base(name, "i2c_slave", identity, i2cs_core, frame, faults, period),
      bus_device(i2cs_core), i2cs_params(i2cs_core.reset_address()), frame_(frame) {
    i2c.bind(*this);
    own_param(i2cs_params.address_reset);
    own_param(i2cs_params.external_write_wins);
    own_param(i2cs_params.clock_stretch);
    own_param(i2cs_params.synchronizer_stages);
    // TOP-02: with no master driving, the pull-ups hold both lines high.
    engine_.record_input(in_port_scl, 0, 1);
    engine_.record_input(in_port_sda, 0, 1);
    deviation(read_pointer_id, read_pointer_text);
}

void lt::validate_params(std::vector<std::string>& why) const { i2cs_params.validate(why); }

void lt::write_ip_stats(std::ostream& o) const {
    write_core_stats(o, i2cs_core.counted(), commands());
    o << ",\"answer_mismatches\":" << mismatches_;
}

void lt::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record", "the I2C slave drives no port " + std::to_string(r.port));
}

void lt::after_access() {
    lt_view_base::after_access();
    check_answers();
}

// The platform's settle, at quantum synchronisation, pause, EXIT and end of simulation, applies
// edges with no access after them: a sample among them is checked here.
void lt::after_settle() { check_answers(); }

bool lt::begin(const sc_time& delay, const i2cm::bus_timing& t, std::uint64_t& first) {
    const sc_time at = sc_time_stamp() + delay;
    if (t.clock != period() || t.quarter == 0) {
        model_fault("bus-timing", "a command's bit timing (clock " + t.clock.to_string() +
                                      ", quarter " + std::to_string(t.quarter) +
                                      " clocks) does not fit this slave's clock " +
                                      period().to_string() + " (CLK-01: one clock)");
        return false;
    }
    first = cycle_of(at);
    if (edge_time(first) != at) {
        model_fault("bus-timing", "a command starts at " + at.to_string() +
                                      ", which is not a clock edge");
        return false;
    }
    // Apply every edge up to the command's first: the core then holds the state the master's
    // drive starts from, with every core access made before it. The settle checks the answers.
    settle(at);
    return true;
}

void lt::drive_lines(const schedule& s, bool, bool) {
    // Each change is made on its edge and seen by the synchroniser on the next one.
    for (const auto& d : s.drives) {
        const sc_time delay = edge_time(d.edge) - sc_time_stamp();
        record_device_input(in_port_scl, delay, d.scl ? 1u : 0u);
        record_device_input(in_port_sda, delay, d.sda ? 1u : 0u);
    }
}

void lt::raise_lines(const sc_time& delay) {
    const sc_time at = sc_time_stamp() + delay;
    const std::uint64_t edge = cycle_of(at);
    if (edge_time(edge) != at) {
        model_fault("bus-timing", "the master lets go of the lines at " + at.to_string() +
                                      ", which is not a clock edge");
        return;
    }
    // The master uses no sample on a later edge. The one it would use on this edge was taken before
    // the reset, which cannot have changed it: it is compared, whichever block is settled first.
    answers_.forget_from(edge + 1);
    for (const std::uint32_t line : {in_port_scl, in_port_sda}) {
        engine_.drop_inputs(line, at.value()); // what was left of the command's drive
        record_device_input(line, delay, 1u);
    }
}

void lt::answered(const bus_command& c, const core::prediction& p,
                  const std::vector<std::uint64_t>& samples, std::uint32_t sync) {
    deviation("LT-I2C-SLAVE-ANSWER-AT-START",
              "a command is one call, answered when it starts, with the resets published by then. If "
              "a later reset or core write changes what the slave drives at one of the master's "
              "samples, the master already has the wrong answer: the view reports it as a model "
              "fault, answer-mismatch (I2CS-02, RST-01)");
    // What the master was told, to compare with what the slave then does.
    std::vector<answered_bit> bits;
    for (std::size_t i = 0; i < samples.size(); ++i)
        bits.push_back({samples[i], samples[i] + sync + 1, p.sda_oe[i]});
    answers_.add(bits);
    // A byte captured after the READ's first edge and sent in it: the answer used the registers as
    // they were then, so a core write before the capture can change it.
    if (c.op == bus_op::read && !p.loads.empty())
        deviation("LT-I2C-SLAVE-LATE-LOAD",
                  "a READ started before the slave captured the byte it sends; the answer assumes "
                  "no core write to that register in between (I2CS-09)");
}

void lt::check_answers() {
    answers_.check(eng().applied(), i2cs_core.sda_low(), [this](const answered_bit& b) {
        ++mismatches_; // one report for the command
        engine_.report_fault(
            fault_kind::model_fault, "answer-mismatch",
            std::string("the master was answered that the slave ") +
                (b.level ? "pulls SDA low" : "releases SDA") +
                " for its sample in this cycle, and the slave did not: a reset or core write changed "
                "the answer after the command started (LT-I2C-SLAVE-ANSWER-AT-START)",
            b.cycle);
    });
}

// ---- UT -------------------------------------------------------------------------------------

ut::ut(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults)
    : core_holder(desc), ut_view_base(name, "i2c_slave", identity, i2cs_core, faults),
      bus_device(i2cs_core), i2cs_params(i2cs_core.reset_address()) {
    i2c.bind(*this);
    own_param(i2cs_params.address_reset);
    own_param(i2cs_params.external_write_wins);
    own_param(i2cs_params.clock_stretch);
    own_param(i2cs_params.synchronizer_stages);
    // TOP-02: with no master driving, the pull-ups hold both lines high.
    engine_.record_input(in_port_scl, 0, 1);
    engine_.record_input(in_port_sda, 0, 1);
    deviation(read_pointer_id, read_pointer_text);
}

void ut::validate_params(std::vector<std::string>& why) const { i2cs_params.validate(why); }

void ut::write_ip_stats(std::ostream& o) const {
    write_core_stats(o, i2cs_core.counted(), commands());
}

void ut::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record", "the I2C slave drives no port " + std::to_string(r.port));
}

bool ut::begin(const sc_time&, const i2cm::bus_timing& t, std::uint64_t& first) {
    if (t.quarter == 0) {
        model_fault("bus-timing", "a command came with no bit timing (quarter 0 clocks)");
        return false;
    }
    first = step();
    deviation("UT-I2C-SLAVE-IN-CALL",
              "UT has no clock: each bus command runs within the master's call, over the master's "
              "clocks as this view's steps, so the registers and STATUS hold its result when the "
              "call returns (I2CS-02)");
    return true;
}

void ut::raise_lines(const sc_time&) {
    // Recorded at this step and seen on the next; stepped until the slave has acted on it.
    record_device_input(in_port_scl, 1u, 0);
    record_device_input(in_port_sda, 1u, i2cs_params.synchronizer_stages.get_value() + 1);
}

void ut::drive_lines(const schedule& s, bool scl, bool) {
    // Each change is recorded at its step and seen on the next. The steps up to a change re-record
    // the SCL level already in force, which changes nothing.
    for (const auto& d : s.drives) {
        if (d.edge > step())
            record_device_input(in_port_scl, scl ? 1u : 0u, unsigned(d.edge - step()));
        record_device_input(in_port_scl, d.scl ? 1u : 0u, 0);
        record_device_input(in_port_sda, d.sda ? 1u : 0u, 0);
        scl = d.scl;
    }
    if (s.end > step()) record_device_input(in_port_scl, scl ? 1u : 0u, unsigned(s.end - step()));
}

} // namespace kalam::ip::i2cs
