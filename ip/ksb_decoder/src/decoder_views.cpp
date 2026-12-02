// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : decoder_views.cpp
// Created     : 2026-11-26
// Description : KSB address decoder untimed and loosely timed views.
// =============================================================================
// KSB address decoder views. Routing and the statistics names only: what an unmapped access
// means is in decoder_core, and when it happens is the shared engine's.
#include <kalam/ip/ksb_decoder/decoder_views.hpp>

#include <ostream>
#include <stdexcept>
#include <string>

namespace kalam::ip::ksb_decoder {

using namespace sc_core;

namespace {

std::string no_output(const output_record& r) {
    return "the decoder drives no output, yet port " + std::to_string(r.port) + " changed";
}

// Contract C9: the decoder's own answers are the unmapped ones (MAP-02, MAP-07).
void unmapped_stats(std::ostream& o, const engine_stats& s) {
    o << ",\"unmapped_reads\":" << s.reads << ",\"unmapped_writes\":" << s.writes;
}

} // namespace

// ---- router ---------------------------------------------------------------------------------

router::router(sc_module_name name, const address_map& map, tlm::tlm_target_socket<32>& unmapped)
    : sc_module(name), ksb("ksb"), dmem("dmem"), map_(map), unmapped_("unmapped") {
    ksb.register_b_transport(this, &router::b_transport);
    ksb.register_transport_dbg(this, &router::transport_dbg);
    for (const unsigned s : map_.slots())
        slots_[s] = std::make_unique<initiator_socket>(("slot_" + std::to_string(s)).c_str());
    unmapped_.bind(unmapped);
}

router::initiator_socket& router::slot(unsigned k) {
    if (k >= slots_.size() || !slots_[k])
        throw std::out_of_range("peripheral slot " + std::to_string(k) + " holds no instance");
    return *slots_[k];
}

router::initiator_socket& router::to(const route& r) {
    switch (r.to) {
    case target::dmem:
        return dmem;
    case target::peripheral:
        return slot(r.slot);
    case target::unmapped:
        break;
    }
    return unmapped_;
}

void router::b_transport(tlm::tlm_generic_payload& gp, sc_time& delay) {
    const std::uint64_t address = gp.get_address();
    if (address > 0xffffffffull) { // not a KSB address: the decoder's own view refuses it whole
        unmapped_->b_transport(gp, delay);
        return;
    }
    const route r = map_.select(static_cast<std::uint32_t>(address));
    gp.set_address(r.offset);
    to(r)->b_transport(gp, delay);
    gp.set_address(address);
}

unsigned int router::transport_dbg(tlm::tlm_generic_payload& gp) {
    const std::uint64_t address = gp.get_address();
    if (address > 0xffffffffull) return unmapped_->transport_dbg(gp);
    const route r = map_.select(static_cast<std::uint32_t>(address));
    gp.set_address(r.offset);
    const unsigned int n = to(r)->transport_dbg(gp);
    gp.set_address(address);
    return n;
}

// ---- views ----------------------------------------------------------------------------------

lt::lt(sc_module_name name, const config_identity& identity, const control_frame& frame,
       fault_sink& faults, const sc_time& period, const address_map& map)
    : lt_view_base(name, "decoder", identity, unmapped, frame, faults, period),
      route_("route", map, socket) {}

void lt::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record", no_output(r));
}

void lt::write_ip_stats(std::ostream& o) const { unmapped_stats(o, eng().stats()); }

ut::ut(sc_module_name name, const config_identity& identity, fault_sink& faults,
       const address_map& map)
    : ut_view_base(name, "decoder", identity, unmapped, faults), route_("route", map, socket) {}

void ut::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record", no_output(r));
}

void ut::write_ip_stats(std::ostream& o) const { unmapped_stats(o, eng().stats()); }

} // namespace kalam::ip::ksb_decoder
