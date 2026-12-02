// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spim_views.hpp
// Created     : 2026-11-27
// Description : SPI master UT and LT views and their device ports.
// =============================================================================
// SPI master timing views (UT, LT) and their transaction-level device ports. The views own timing,
// ports, parameters and deviations only; the function is in spim_core.
#pragma once
#include <kalam/ip/spim/spi_bus.hpp>
#include <kalam/ip/spim/spim_core.hpp>
#include <kalam/ip/view.hpp>

#include <array>
#include <iosfwd>
#include <string>
#include <vector>

namespace kalam::ip::spim {

// The SPI master's own parameters, shared by both views.
struct params {
    cci::cci_param<unsigned> chip_selects;
    cci::cci_param<unsigned> clkdiv_reset;
    explicit params(const regs::bank_desc& desc);
    // Appends one refusal per unsupported value; returns true when all are supported.
    bool validate(std::vector<std::string>& why) const;

private:
    unsigned generated_clkdiv_reset_;
};

// One port per chip select (spim_cs_n[0], spim_cs_n[1]); each binds at most one device, since two
// devices on one select would both drive MISO. An unbound select is allowed: nothing is wired.
class device_ports {
public:
    sc_core::sc_port<spi_device_if, 1, sc_core::SC_ZERO_OR_MORE_BOUND> cs0{"cs0"};
    sc_core::sc_port<spi_device_if, 1, sc_core::SC_ZERO_OR_MORE_BOUND> cs1{"cs1"};

    std::uint64_t undriven_transfers() const { return undriven_; }

protected:
    // Deliver one record. For a transfer, returns true and sets `miso` to the byte the selected
    // device drove, or 0 when no device is selected (an undriven MISO samples 0, as every
    // undriven input does). Returns false for a record this IP never emits.
    bool send(const output_record& r, const sc_core::sc_time& delay,
              const sc_core::sc_time& period, bool& is_transfer, std::uint8_t& miso);
    void write_port_stats(std::ostream&) const;

private:
    std::array<int, chip_selects> selected_{{-1, -1}}; // -1: not yet published
    std::uint64_t undriven_ = 0;
    sc_core::sc_port<spi_device_if, 1, sc_core::SC_ZERO_OR_MORE_BOUND>& port(std::uint32_t i) {
        return i == 0 ? cs0 : cs1;
    }
};

struct core_holder {
    core spim_core;
    explicit core_holder(const regs::bank_desc& d) : spim_core(d) {}
};

// LT: BUSY lasts 16 x (CLKDIV + 1) clocks from the edge after the TXDATA store (SPIM-02,
// SPIM-06). The selected device answers the whole byte when the transfer starts; RXDATA is loaded
// at the completion edge.
class lt final : private core_holder, public lt_view_base, public device_ports {
public:
    params spim_params;

    lt(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_core::sc_time& period);

    const core& functional_core() const { return spim_core; }

private:
    bool undriven_reported_ = false;
    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

// UT: no time passes, so a transfer completes within its TXDATA store and BUSY is never observed
// (deviation UT-TRANSFER-INSTANT).
class ut final : private core_holder, public ut_view_base, public device_ports {
public:
    params spim_params;

    ut(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults);

    const core& functional_core() const { return spim_core; }

private:
    bool pending_ = false; // a transfer started in this access; its reply is not yet recorded
    std::uint8_t pending_miso_ = 0;
    bool undriven_reported_ = false;
    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
    void after_access() override;
};

} // namespace kalam::ip::spim
