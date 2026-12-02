// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : return_path.hpp
// Created     : 2026-11-13
// Description : Readiness fixture: a pure TLM read target and its return path to RTL.
// =============================================================================
#pragma once

#include <array>
#include <cstdint>
#include <iostream>
#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>
#include <tlm_utils/simple_target_socket.h>

// A pure private target. This function is deliberately implemented byte-wise;
// the checker independently computes the expected word from its request history.
class ReadTarget final : public sc_core::sc_module {
public:
    tlm_utils::simple_target_socket<ReadTarget> socket{"socket"};
    unsigned calls = 0;

    explicit ReadTarget(sc_core::sc_module_name name) : sc_module(name) {
        socket.register_b_transport(this, &ReadTarget::read);
    }

private:
    void read(tlm::tlm_generic_payload& payload, sc_core::sc_time& delay) {
        if (payload.get_command() != tlm::TLM_READ_COMMAND || !payload.get_data_ptr()
            || payload.get_data_length() != 4 || payload.get_streaming_width() != 4
            || payload.get_byte_enable_ptr() || (payload.get_address() & 3U)
            || delay != sc_core::SC_ZERO_TIME) {
            payload.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
            return;
        }
        constexpr std::array<unsigned char, 4> mask{0xc3, 0x39, 0x5a, 0xa5};
        for (unsigned i = 0; i < 4; ++i) {
            payload.get_data_ptr()[i] = static_cast<unsigned char>(payload.get_address() >> (8 * i)) ^ mask[i];
        }
        ++calls;
        payload.set_dmi_allowed(false);
        payload.set_response_status(tlm::TLM_OK_RESPONSE);
    }
};

class ReturnPath final : public sc_core::sc_module {
public:
    sc_core::sc_in<sc_dt::sc_uint<32>> address_i{"address_i"};
    sc_core::sc_in<bool> read_i{"read_i"};
    sc_core::sc_out<sc_dt::sc_uint<32>> rdata_o{"rdata_o"};
    tlm_utils::simple_initiator_socket<ReturnPath> socket{"socket"};
    bool failed = false;

    ReturnPath(sc_core::sc_module_name name, bool stale, bool skip_update)
        : sc_module(name), stale_(stale), skip_update_(skip_update) {
        SC_METHOD(update);
        sensitive << address_i << read_i;
    }

private:
    bool stale_;
    bool skip_update_;
    unsigned requests_ = 0;
    std::uint32_t previous_ = 0;

    void update() {
        if (!read_i.read()) {
            rdata_o.write(0);
            previous_ = 0;
            requests_ = 0;
            return;
        }
        std::array<unsigned char, 4> bytes{};
        tlm::tlm_generic_payload payload;
        payload.set_command(tlm::TLM_READ_COMMAND);
        payload.set_address(address_i.read().to_uint());
        payload.set_data_ptr(bytes.data());
        payload.set_data_length(4);
        payload.set_streaming_width(4);
        payload.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
        sc_core::sc_time delay = sc_core::SC_ZERO_TIME;
        const auto before = sc_core::sc_time_stamp();
        socket->b_transport(payload, delay);
        if (payload.get_response_status() != tlm::TLM_OK_RESPONSE
            || delay != sc_core::SC_ZERO_TIME || sc_core::sc_time_stamp() != before) {
            failed = true;
            std::cerr << "TRANSPORT_FAILURE time=" << before << '\n';
            return;
        }
        std::uint32_t fresh = 0;
        for (unsigned i = 0; i < 4; ++i) fresh |= std::uint32_t(bytes[i]) << (8 * i);
        ++requests_;
        if (skip_update_ && requests_ == 2) return;
        rdata_o.write(stale_ ? previous_ : fresh);
        previous_ = fresh;
    }
};
