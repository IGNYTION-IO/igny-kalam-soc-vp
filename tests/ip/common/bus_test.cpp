// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : bus_test.cpp
// Created     : 2026-12-01
// Description : Tests for the IP tests' TLM bus initiator.
// =============================================================================
// The IP tests' bus initiator attaches a typed access_status that lives on its stack. If the
// target throws, the payload must still release it: otherwise the payload's destructor frees an
// object it does not own and the test process dies instead of reporting the exception.
#include "bus.hpp"
#include "check.hpp"

#include <tlm_utils/simple_target_socket.h>

#include <stdexcept>
#include <string>

using namespace sc_core;
using namespace kalam::test;

namespace {

struct throwing_target final : sc_module {
    tlm_utils::simple_target_socket<throwing_target, 32> socket{"socket"};
    explicit throwing_target(sc_module_name n) : sc_module(n) {
        socket.register_b_transport(this, &throwing_target::b_transport);
    }
    void b_transport(tlm::tlm_generic_payload&, sc_time&) {
        throw std::runtime_error("target failed");
    }
};

struct bench final : sc_module {
    initiator cpu{"cpu"};
    throwing_target target{"target"};
    std::string caught;
    bool returned = false;
    explicit bench(sc_module_name n) : sc_module(n) {
        cpu.socket.bind(target.socket);
        SC_THREAD(run);
    }
    void run() {
        for (int i = 0; i < 2; ++i) {
            try {
                cpu.access(tlm::TLM_READ_COMMAND, 0, 0, SC_ZERO_TIME);
                returned = true;
            } catch (const std::runtime_error& e) {
                caught = e.what();
            }
        }
    }
};

} // namespace

int sc_main(int argc, char** argv) {
    bench b("bench");
    sc_start(SC_ZERO_TIME);
    add_case("A target that throws: the exception reaches the caller and the initiator releases its "
             "access_status, so the payload never frees it", [&] {
        CHECK_EQ(b.caught, std::string("target failed"));
        CHECK(!b.returned);
    });
    return kalam::test::run_all(argc > 1 ? argv[1] : "");
}
