// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : bus.hpp
// Created     : 2026-11-14
// Description : TLM bus initiator for the IP tests.
// =============================================================================
// A TLM bus initiator for the IP tests: one access per call, with the typed access_status
// attached, and a helper that waits until a time.
#pragma once
#include "check.hpp"

#include <kalam/ip/view.hpp>

#include <tlm_utils/simple_initiator_socket.h>

#include <cstring>

namespace kalam::test {

using namespace sc_core;

struct initiator final : sc_module {
    tlm_utils::simple_initiator_socket<initiator, 32> socket{"socket"};
    explicit initiator(sc_module_name n) : sc_module(n) {}

    struct result {
        tlm::tlm_response_status response;
        std::uint32_t data;
        kalam::access_status status;
    };
    result access(tlm::tlm_command cmd, std::uint64_t off, std::uint32_t v, sc_time delay,
                  unsigned len = 4, const unsigned char* be = nullptr, unsigned be_len = 0,
                  unsigned streaming = 0) {
        tlm::tlm_generic_payload gp;
        unsigned char data[4];
        for (unsigned i = 0; i < 4; ++i) data[i] = (v >> (8 * i)) & 0xff;
        unsigned char be_copy[4] = {};
        if (be) std::memcpy(be_copy, be, be_len);
        kalam::access_status st;
        // The payload frees every extension still attached when it is destroyed, and `st` lives
        // on this stack: release it on every exit, a throwing target included.
        struct release {
            tlm::tlm_generic_payload& gp;
            kalam::access_status& st;
            ~release() { gp.clear_extension(&st); }
        } guard{gp, st};
        gp.set_command(cmd);
        gp.set_address(off);
        gp.set_data_ptr(data);
        gp.set_data_length(len);
        gp.set_streaming_width(streaming ? streaming : len);
        gp.set_byte_enable_ptr(be ? be_copy : nullptr);
        gp.set_byte_enable_length(be ? be_len : 0);
        gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
        gp.set_extension(&st);
        socket->b_transport(gp, delay);
        std::uint32_t r = 0;
        for (unsigned i = 0; i < len && i < 4; ++i) r |= std::uint32_t(data[i]) << (8 * i);
        return {gp.get_response_status(), r, st};
    }
    std::uint32_t read(std::uint32_t off, sc_time delay = SC_ZERO_TIME) {
        const auto r = access(tlm::TLM_READ_COMMAND, off, 0, delay);
        CHECK(r.response == tlm::TLM_OK_RESPONSE);
        return r.data;
    }
    void write(std::uint32_t off, std::uint32_t v, sc_time delay = SC_ZERO_TIME) {
        const auto r = access(tlm::TLM_WRITE_COMMAND, off, v, delay);
        CHECK(r.response == tlm::TLM_OK_RESPONSE);
    }
};

inline void wait_until(const sc_time& t) {
    if (t > sc_time_stamp()) wait(t - sc_time_stamp());
}

} // namespace kalam::test
