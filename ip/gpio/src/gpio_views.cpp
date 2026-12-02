// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : gpio_views.cpp
// Created     : 2026-11-14
// Description : GPIO untimed and loosely timed views and device ports.
// =============================================================================
// GPIO timing views. Timing and ports only: no register decode, values or effects here.
#include <kalam/ip/gpio/gpio_views.hpp>

#include <bitset>

namespace kalam::ip::gpio {

using namespace sc_core;

namespace {
unsigned bank_width(const regs::bank_desc& d) {
    // OUT is the first register of every GPIO bank; its writable bits are the pins.
    return static_cast<unsigned>(std::bitset<32>(d.registers[0].writable_mask).count());
}
constexpr unsigned spec_sync_stages = 2; // TOP-03, GPIO-01
} // namespace

params::params(const regs::bank_desc& desc)
    : gpio_width("gpio_width", bank_width(desc)),
      input_sync_stages("input_sync_stages", spec_sync_stages) {
    describe_param(gpio_width, {"structural", "SPEC:2", "ut,lt", "mirrored",
                                "Number of GPIO pins; changes the register map and kalam.h",
                                "the width the register bank was generated for (8 by default)"});
    describe_param(input_sync_stages,
                   {"behavioral", "TOP-03, GPIO-01", "ut,lt", "mirrored",
                    "Input synchroniser depth; changes when IN follows gpio_i",
                    "2 (no other value has a defined behaviour)"});
}

bool params::validate(const core& c, std::vector<std::string>& why) const {
    bool ok = true;
    const unsigned width = static_cast<unsigned>(std::bitset<32>(c.pin_mask()).count());
    if (gpio_width.get_value() != width) {
        why.push_back(gpio_width.name() + std::string(" = ") +
                      std::to_string(gpio_width.get_value()) +
                      " refused (class structural, allowed " + std::to_string(width) +
                      "): the register bank was generated for " + std::to_string(width) +
                      " pins; regenerate it for another width");
        ok = false;
    }
    if (input_sync_stages.get_value() != spec_sync_stages) {
        why.push_back(input_sync_stages.name() + std::string(" = ") +
                      std::to_string(input_sync_stages.get_value()) +
                      " refused (class behavioral, allowed 2): no other synchroniser depth has a "
                      "defined behaviour");
        ok = false;
    }
    return ok;
}

// ---- LT -------------------------------------------------------------------------------------

lt::lt(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_time& period)
    : core_holder(desc), lt_view_base(name, "gpio", identity, gpio_core, frame, faults, period),
      pins_out("pins_out"), pins_in("pins_in"), gpio_params(desc) {
    pins_in.bind(*this);
    own_param(gpio_params.gpio_width);
    own_param(gpio_params.input_sync_stages);
}

void lt::validate_params(std::vector<std::string>& why) const {
    gpio_params.validate(gpio_core, why);
}

void lt::gpio_i(std::uint32_t value, const sc_time& delay) {
    record_device_input(in_port_gpio_i, delay, value);
}

void lt::deliver_to_devices(const output_record& r, const sc_time& delay) {
    for (int i = 0; i < pins_out.size(); ++i) {
        if (r.port == out_port_gpio_o) pins_out[i]->gpio_o(r.value, delay);
        else pins_out[i]->gpio_oe(r.value, delay);
    }
}

// ---- UT -------------------------------------------------------------------------------------

ut::ut(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults)
    : core_holder(desc), ut_view_base(name, "gpio", identity, gpio_core, faults),
      pins_out("pins_out"), pins_in("pins_in"), gpio_params(desc) {
    pins_in.bind(*this);
    own_param(gpio_params.gpio_width);
    own_param(gpio_params.input_sync_stages);
}

void ut::validate_params(std::vector<std::string>& why) const {
    gpio_params.validate(gpio_core, why);
}

void ut::gpio_i(std::uint32_t value, const sc_time&) {
    // UT has no clock: the synchroniser is stepped through at once, so IN follows gpio_i at the
    // next access. The function is the core's own; only GPIO-01's latency is invisible.
    deviation("UT-INPUT-LATENCY",
              "GPIO-01's two-cycle input latency is not observable at UT; IN follows gpio_i at the "
              "next access");
    record_device_input(in_port_gpio_i, value, spec_sync_stages);
}

void ut::deliver_to_devices(const output_record& r, const sc_time& delay) {
    for (int i = 0; i < pins_out.size(); ++i) {
        if (r.port == out_port_gpio_o) pins_out[i]->gpio_o(r.value, delay);
        else pins_out[i]->gpio_oe(r.value, delay);
    }
}

} // namespace kalam::ip::gpio
