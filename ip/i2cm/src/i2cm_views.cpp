// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2cm_views.cpp
// Created     : 2026-11-27
// Description : I2C master UT and LT timing views and bus port.
// =============================================================================
// I2C master timing views. Timing, ports and parameters only: no register decode, values or
// effects here.
#include <kalam/ip/i2cm/i2cm_views.hpp>

#include <ostream>

namespace kalam::ip::i2cm {

using namespace sc_core;

namespace {
unsigned generated_reset(const regs::bank_desc& d) {
    // PRESC is the second register of every I2C master bank (the core checks the layout).
    return d.registers[1].reset_value & d.registers[1].stored_mask;
}
} // namespace

params::params(const regs::bank_desc& desc)
    : presc_reset("presc_reset", generated_reset(desc)), clock_stretch("clock_stretch", true),
      generated_presc_reset_(generated_reset(desc)) {
    describe_param(presc_reset,
                   {"behavioral", "SPEC:9 (PRESC reset)", "ut,lt", "mirrored",
                    "PRESC after reset, so the SCL rate firmware gets before it writes PRESC",
                    "the generated reset value, 62 (another value needs a reviewed variant "
                    "contract)"});
    describe_param(clock_stretch,
                   {"behavioral", "I2CM-02", "ut,lt", "mirrored",
                    "Whether the master waits while a slave holds SCL low",
                    "true (false needs a reviewed variant contract)"});
}

bool params::validate(std::vector<std::string>& why) const {
    bool ok = true;
    if (presc_reset.get_value() != generated_presc_reset_) {
        why.push_back(presc_reset.name() + std::string(" = ") +
                      std::to_string(presc_reset.get_value()) +
                      " refused (class behavioral, allowed " +
                      std::to_string(generated_presc_reset_) +
                      "): another reset value needs a reviewed variant contract");
        ok = false;
    }
    if (!clock_stretch.get_value()) {
        why.push_back(clock_stretch.name() +
                      std::string(" = false refused (class behavioral, allowed true): I2CM-02 "
                                  "requires the master to wait while SCL is held low, and no "
                                  "variant without it has a reviewed contract"));
        ok = false;
    }
    return ok;
}

// ---- bus port -------------------------------------------------------------------------------

bool bus_port::send(const output_record& r, const sc_time& delay, const sc_time& period,
                    std::uint32_t presc, bool scl_high, reply& combined) {
    if (r.port != out_port_command) return false;
    const command c = command::unpack(r.value);
    // I2CM-07: the quarter protocol every device sees, on this master's clock.
    const auto own_wait = std::uint32_t(q1_wait_clocks(presc));
    const bus_timing timing{period, presc + 1u, own_wait, sync_clocks, scl_high};
    combined = reply{}; // wired-AND with nobody pulling: SDA high, no ACK, no stretch
    bit_stretch stretch{}; // per bit, the longest any device held SCL low
    auto widen = [&stretch](unsigned b, const sc_time& s) {
        if (s > stretch[b]) stretch[b] = s;
    };
    for (int i = 0; i < bus.size(); ++i) {
        switch (c.op) {
        case operation::start: widen(0, bus[i]->start(delay, timing)); break;
        case operation::stop: widen(0, bus[i]->stop(delay, timing)); break;
        case operation::write: {
            const write_reply w = bus[i]->write(c.data, delay, timing);
            combined.ack = combined.ack || w.ack;
            for (unsigned b = 0; b < byte_bits; ++b) widen(b, w.stretch[b]);
            break;
        }
        case operation::read: {
            const read_reply d = bus[i]->read(c.nack, delay, timing);
            combined.data = std::uint8_t(combined.data & d.data);
            for (unsigned b = 0; b < byte_bits; ++b) widen(b, d.stretch[b]);
            break;
        }
        default: return false;
        }
    }
    if (period == SC_ZERO_TIME) return true;
    // I2CM-07: quarter 2 starts on the third rising edge after SCL is high, when that is later than
    // PRESC + 1 clocks after quarter 1 starts. The edges count from the first one after the hold
    // ends, so the whole clocks in it are what matters. The result takes the place of the wait the
    // bit has without a stretch; it does not add to it.
    std::uint64_t total = 0;
    for (unsigned b = 0; b < byte_bits; ++b) {
        if (stretch[b] == SC_ZERO_TIME) continue;
        // Capped so that nine bits cannot wrap the sum, above anything the reply input holds.
        constexpr std::uint64_t cap = std::uint64_t(2) * reply::max_stretch;
        const std::uint64_t held = stretch[b].value() / period.value();
        const std::uint64_t unstretched = b == 0 && scl_high ? 0 : own_wait;
        total += q1_wait_clocks(presc, held > cap ? cap : held) - unstretched;
    }
    if (total > reply::max_stretch) ++saturated_;
    combined.stretch = std::uint32_t(total > reply::max_stretch ? reply::max_stretch : total);
    return true;
}

bool bus_port::let_go(const output_record& r, const sc_time& delay) {
    if (r.port != out_port_release) return false;
    for (int i = 0; i < bus.size(); ++i) bus[i]->release(delay);
    return true;
}

void bus_port::write_port_stats(std::ostream& o) const {
    o << ",\"saturated_stretches\":" << saturated_;
}

namespace {
// `timed` is false at UT, where no time passes: a statistic measured in time is not available
// there and prints "n/a (UT)", never a number (contract C3, C9).
void write_cycles(std::ostream& o, const char* name, std::uint64_t v, bool timed) {
    o << ",\"" << name << "\":";
    if (timed) o << v;
    else o << "\"n/a (UT)\"";
}

void write_core_stats(std::ostream& o, const counts& c, bool timed) {
    o << ",\"starts\":" << c.starts << ",\"stops\":" << c.stops << ",\"byte_writes\":" << c.writes
      << ",\"byte_reads\":" << c.reads << ",\"completed\":" << c.completed
      << ",\"nacked_writes\":" << c.nacked_writes;
    write_cycles(o, "busy_cycles", c.busy_cycles, timed);
    write_cycles(o, "stretch_cycles", c.stretch_cycles, timed);
    o << ",\"cmd_ignored_disabled\":" << c.cmd_ignored_disabled
      << ",\"cmd_ignored_busy\":" << c.cmd_ignored_busy
      << ",\"cmd_ignored_illegal\":" << c.cmd_ignored_illegal
      << ",\"config_ignored_busy\":" << c.config_ignored_busy
      << ",\"aborted_by_reset\":" << c.aborted_by_reset;
}
} // namespace

// ---- LT -------------------------------------------------------------------------------------

lt::lt(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_time& period)
    : core_holder(desc),
      lt_view_base(name, "i2c_master", identity, i2cm_core, frame, faults, period),
      i2cm_params(desc) {
    own_param(i2cm_params.presc_reset);
    own_param(i2cm_params.clock_stretch);
}

void lt::validate_params(std::vector<std::string>& why) const { i2cm_params.validate(why); }

void lt::write_ip_stats(std::ostream& o) const {
    write_core_stats(o, i2cm_core.counted(), true);
    write_port_stats(o);
}

void lt::deliver_to_devices(const output_record& r, const sc_time& delay) {
    if (let_go(r, delay)) return;
    reply combined;
    const std::uint64_t saturated_before = saturated_stretches();
    if (!send(r, delay, period(), i2cm_core.command_presc(), i2cm_core.command_found_scl_high(),
              combined)) {
        model_fault("unexpected-record", "the I2C master drives no port " + std::to_string(r.port));
        return;
    }
    const operation op = command::unpack(r.value).op;
    if (op == operation::write || op == operation::read)
        deviation("LT-I2C-BYTE-REPLY",
                  "the devices answer a whole byte, its ACK and any clock stretch when the WRITE "
                  "or READ starts; SDA and SCL are not sampled bit by bit (I2CM-01, I2CM-02)");
    if (saturated_stretches() != saturated_before)
        diagnostic(severity::error, "stretch-saturated",
                   "a clock stretch longer than the reply input holds was shortened");
    // The reply is the input from the command's start edge: the next edge samples the stretch, a
    // WRITE's ACK sample edge the ACK, the completion edge the byte. Recorded straight into the
    // engine, which is mid-edge.
    engine_.record_input(in_port_reply, (sc_time_stamp() + delay).value(), combined.pack());
}

// ---- UT -------------------------------------------------------------------------------------

ut::ut(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults)
    : core_holder(desc), ut_view_base(name, "i2c_master", identity, i2cm_core, faults),
      i2cm_params(desc) {
    own_param(i2cm_params.presc_reset);
    own_param(i2cm_params.clock_stretch);
}

void ut::validate_params(std::vector<std::string>& why) const { i2cm_params.validate(why); }

void ut::write_ip_stats(std::ostream& o) const {
    write_core_stats(o, i2cm_core.counted(), false);
    write_port_stats(o);
}

void ut::deliver_to_devices(const output_record& r, const sc_time& delay) {
    if (let_go(r, delay)) return;
    reply combined;
    // UT has no clock: a stretch takes no time, so it is not passed on, and the devices get the
    // command's quarter protocol with a zero clock.
    if (!send(r, delay, SC_ZERO_TIME, i2cm_core.command_presc(),
              i2cm_core.command_found_scl_high(), combined)) {
        model_fault("unexpected-record", "the I2C master drives no port " + std::to_string(r.port));
        return;
    }
    pending_ = true;
    pending_reply_ = combined.pack();
}

void ut::after_access() {
    ut_view_base::after_access(); // the access's own edge: a CMD store starts its command
    if (!pending_) return;
    pending_ = false;
    deviation("UT-COMMAND-INSTANT",
              "UT has no clock: a command completes within its CMD store, so BUSY is never "
              "observed and STATUS and RXDATA hold its result at the next access (I2CM-04, "
              "I2CM-07)");
    // The reply is the input from the start edge; stepping through the remaining edges reaches
    // the completion edge before b_transport returns.
    record_device_input(in_port_reply, pending_reply_, i2cm_core.remaining());
}

} // namespace kalam::ip::i2cm
