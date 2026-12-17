// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spim_views.cpp
// Created     : 2026-11-27
// Description : SPI master UT and LT views: device ports, parameters and statistics.
// =============================================================================
// SPI master timing views. Timing, ports and parameters only: no register decode, values or
// effects here.
#include <kalam/ip/spim/spim_views.hpp>

#include <ostream>

namespace kalam::ip::spim {

using namespace sc_core;

namespace {
unsigned generated_reset(const regs::bank_desc& d) {
    // CLKDIV is the second register of every SPI master bank (the core checks the layout).
    return d.registers[1].reset_value & d.registers[1].stored_mask;
}
} // namespace

params::params(const regs::bank_desc& desc)
    : chip_selects("chip_selects", spim::chip_selects),
      clkdiv_reset("clkdiv_reset", generated_reset(desc)),
      generated_clkdiv_reset_(generated_reset(desc)) {
    describe_param(chip_selects, {"structural", "SPEC:2", "ut,lt", "mirrored",
                                  "Number of spim_cs_n lines; changes CTRL.CS_SEL and kalam.h",
                                  "2 (another count needs a reviewed variant contract)"});
    describe_param(clkdiv_reset,
                   {"behavioral", "SPEC:8 (CLKDIV reset)", "ut,lt", "mirrored",
                    "CLKDIV after reset, so the SPI clock firmware gets before it writes CLKDIV",
                    "the generated reset value, 3 (another value needs a reviewed variant "
                    "contract)"});
}

bool params::validate(std::vector<std::string>& why) const {
    bool ok = true;
    if (chip_selects.get_value() != spim::chip_selects) {
        why.push_back(chip_selects.name() + std::string(" = ") +
                      std::to_string(chip_selects.get_value()) +
                      " refused (class structural, allowed 2): the register bank was generated "
                      "for two chip selects, and no other count has a reviewed variant contract");
        ok = false;
    }
    if (clkdiv_reset.get_value() != generated_clkdiv_reset_) {
        why.push_back(clkdiv_reset.name() + std::string(" = ") +
                      std::to_string(clkdiv_reset.get_value()) +
                      " refused (class behavioral, allowed " +
                      std::to_string(generated_clkdiv_reset_) +
                      "): another reset value needs a reviewed variant contract");
        ok = false;
    }
    return ok;
}

// ---- device ports ---------------------------------------------------------------------------

bool device_ports::send(const output_record& r, const sc_time& delay, const sc_time& period,
                        bool& is_transfer, std::uint8_t& miso) {
    is_transfer = false;
    if (r.port == out_port_cs_n) {
        for (std::uint32_t i = 0; i < chip_selects; ++i) {
            const int sel = (r.value & (1u << i)) ? 0 : 1; // active low
            if (sel == selected_[i]) continue;
            selected_[i] = sel;
            if (port(i).size()) port(i)->chip_select(sel == 1, delay);
        }
        return true;
    }
    if (r.port != out_port_transfer) return false;
    const transfer t = transfer::unpack(r.value);
    spi_frame f;
    f.mosi = t.mosi;
    f.cpol = t.cpol;
    f.cpha = t.cpha;
    f.duration = period * static_cast<double>(t.clocks());
    f.clock = period;
    f.half = std::uint32_t(t.clkdiv) + 1u; // SPIM-06: a half period is CLKDIV + 1 clocks
    is_transfer = true;
    const int sel = t.selected();
    if (sel >= 0 && port(std::uint32_t(sel)).size()) {
        miso = port(std::uint32_t(sel))->transfer(f, delay);
    } else {
        miso = 0;
        ++undriven_;
    }
    return true;
}

void device_ports::write_port_stats(std::ostream& o) const {
    o << ",\"undriven_transfers\":" << undriven_;
}

namespace {
// A count of clocks is a time statistic: UT has no clock, so it prints "n/a (UT)" there, never a
// number (Kalam IP contract 3, C3 and C9). Event counts stay numeric at both rungs.
void write_cycles(std::ostream& o, const char* name, std::uint64_t v, bool timed) {
    o << ",\"" << name << "\":";
    if (timed) o << v;
    else o << "\"n/a (UT)\"";
}

void write_core_stats(std::ostream& o, const counts& c, bool timed) {
    o << ",\"transfers\":" << c.transfers << ",\"completed\":" << c.completed;
    write_cycles(o, "busy_cycles", c.busy_cycles, timed);
    o << ",\"tx_ignored_disabled\":"
      << c.tx_ignored_disabled << ",\"tx_ignored_busy\":" << c.tx_ignored_busy
      << ",\"config_ignored_busy\":" << c.config_ignored_busy
      << ",\"aborted_by_reset\":" << c.aborted_by_reset;
}

const char* const undriven_message =
    "a transfer ran with no device on the selected chip select (or none selected); the undriven "
    "MISO samples 0, so RXDATA receives 0";
} // namespace

// ---- LT -------------------------------------------------------------------------------------

lt::lt(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_time& period)
    : core_holder(desc),
      lt_view_base(name, "spi_master", identity, spim_core, frame, faults, period),
      spim_params(desc) {
    own_param(spim_params.chip_selects);
    own_param(spim_params.clkdiv_reset);
}

void lt::validate_params(std::vector<std::string>& why) const { spim_params.validate(why); }

void lt::write_ip_stats(std::ostream& o) const {
    write_core_stats(o, spim_core.counted(), true);
    write_port_stats(o);
}

void lt::deliver_to_devices(const output_record& r, const sc_time& delay) {
    bool is_transfer = false;
    std::uint8_t miso = 0;
    const std::uint64_t undriven_before = undriven_transfers();
    if (!send(r, delay, period(), is_transfer, miso)) {
        model_fault("unexpected-record",
                    "the SPI master drives no port " + std::to_string(r.port));
        return;
    }
    if (!is_transfer) return;
    deviation("LT-SPI-BYTE-REPLY",
              "the selected device answers the whole byte when the transfer starts; MISO is not "
              "sampled bit by bit on spim_sclk edges (SPIM-01, SPIM-06)");
    if (undriven_transfers() != undriven_before && !undriven_reported_) {
        undriven_reported_ = true;
        diagnostic(severity::info, "miso-undriven", undriven_message);
    }
    // The reply is the MISO input from the transfer's start edge; the completion edge samples it.
    // Recorded straight into the engine: the engine is mid-edge, and the wake-up is re-armed when
    // the advance that delivered this record returns.
    engine_.record_input(in_port_miso, (sc_time_stamp() + delay).value(), miso);
}

// ---- UT -------------------------------------------------------------------------------------

ut::ut(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults)
    : core_holder(desc), ut_view_base(name, "spi_master", identity, spim_core, faults),
      spim_params(desc) {
    own_param(spim_params.chip_selects);
    own_param(spim_params.clkdiv_reset);
}

void ut::validate_params(std::vector<std::string>& why) const { spim_params.validate(why); }

void ut::write_ip_stats(std::ostream& o) const {
    write_core_stats(o, spim_core.counted(), false);
    write_port_stats(o);
}

void ut::deliver_to_devices(const output_record& r, const sc_time& delay) {
    bool is_transfer = false;
    std::uint8_t miso = 0;
    const std::uint64_t undriven_before = undriven_transfers();
    // UT has no clock: a frame lasts no time.
    if (!send(r, delay, SC_ZERO_TIME, is_transfer, miso)) {
        model_fault("unexpected-record",
                    "the SPI master drives no port " + std::to_string(r.port));
        return;
    }
    if (!is_transfer) return;
    if (undriven_transfers() != undriven_before && !undriven_reported_) {
        undriven_reported_ = true;
        diagnostic(severity::info, "miso-undriven", undriven_message);
    }
    pending_ = true;
    pending_miso_ = miso;
}

void ut::after_access() {
    ut_view_base::after_access(); // the access's own edge: a TXDATA store starts its transfer
    if (!pending_) return;
    pending_ = false;
    deviation("UT-TRANSFER-INSTANT",
              "UT has no clock: a transfer completes within its TXDATA store, so BUSY is never "
              "observed and RXDATA holds the reply at the next access (SPIM-02, SPIM-06)");
    // The reply is the MISO input from the start edge; stepping through the remaining edges
    // reaches the completion edge before b_transport returns.
    record_device_input(in_port_miso, pending_miso_, spim_core.remaining());
}

} // namespace kalam::ip::spim
