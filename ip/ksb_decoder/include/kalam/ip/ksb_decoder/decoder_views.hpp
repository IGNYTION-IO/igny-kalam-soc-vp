// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : decoder_views.hpp
// Created     : 2026-11-26
// Description : KSB address decoder untimed and loosely timed views.
// =============================================================================
// KSB address decoder views (UT, LT). Contract C1.8: one target socket, plus one initiator socket
// per slave. The router forwards each LSU access, with the address replaced by the offset inside
// the slave's window (C1.2) and nothing else changed, through exactly one initiator socket
// (KSB-05). The slave's response, data, delay and typed status come back unchanged, and the
// address is restored. An access that selects no slave goes to the decoder's own view, whose
// engine answers it (MAP-02, MAP-07) after the K2 admission every IP applies (C1.5').
// The decoder adds no delay at either rung (C2: the initiator's clock covers the bus).
#pragma once
#include <kalam/ip/ksb_decoder/decoder_core.hpp>
#include <kalam/ip/view.hpp>

#include <tlm_utils/simple_initiator_socket.h>
#include <tlm_utils/simple_target_socket.h>

#include <array>
#include <iosfwd>
#include <memory>

namespace kalam::ip::ksb_decoder {

// B10's selection as a TLM interconnect. Rung-free: it has no state, no time and no statistics.
class router final : public sc_core::sc_module {
public:
    using initiator_socket = tlm_utils::simple_initiator_socket<router, 32>;

    tlm_utils::simple_target_socket<router, 32> ksb; // from the LSU
    initiator_socket dmem;                           // to B9 DMEM

    // `unmapped` is the decoder view's own target socket; the router binds to it here.
    router(sc_core::sc_module_name name, const address_map& map,
           tlm::tlm_target_socket<32>& unmapped);

    // The socket of an occupied slot. Throws std::out_of_range for a slot the map leaves empty.
    initiator_socket& slot(unsigned k);
    const address_map& map() const { return map_; }

private:
    const address_map map_;
    std::array<std::unique_ptr<initiator_socket>, address_map::slot_count> slots_;
    initiator_socket unmapped_;

    initiator_socket& to(const route& r);
    void b_transport(tlm::tlm_generic_payload& gp, sc_core::sc_time& delay);
    unsigned int transport_dbg(tlm::tlm_generic_payload& gp);
};

struct unmapped_holder {
    unmapped_core unmapped;
};

// Loosely timed: the decoder's own answers are admitted against the shared control frame.
class lt final : private unmapped_holder, public lt_view_base {
public:
    lt(sc_core::sc_module_name name, const config_identity& identity, const control_frame& frame,
       fault_sink& faults, const sc_core::sc_time& period, const address_map& map);

    tlm_utils::simple_target_socket<router, 32>& ksb() { return route_.ksb; }
    router::initiator_socket& dmem() { return route_.dmem; }
    router::initiator_socket& slot(unsigned k) { return route_.slot(k); }
    const address_map& map() const { return route_.map(); }

private:
    router route_;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
    void write_ip_stats(std::ostream&) const override;
};

// Untimed: the decoder's own answers are steps of its UT view, like any UT IP's accesses.
class ut final : private unmapped_holder, public ut_view_base {
public:
    ut(sc_core::sc_module_name name, const config_identity& identity, fault_sink& faults,
       const address_map& map);

    tlm_utils::simple_target_socket<router, 32>& ksb() { return route_.ksb; }
    router::initiator_socket& dmem() { return route_.dmem; }
    router::initiator_socket& slot(unsigned k) { return route_.slot(k); }
    const address_map& map() const { return route_.map(); }

private:
    router route_;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
    void write_ip_stats(std::ostream&) const override;
};

} // namespace kalam::ip::ksb_decoder
