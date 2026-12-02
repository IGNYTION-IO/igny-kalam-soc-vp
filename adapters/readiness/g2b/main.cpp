// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-13
// Description : Readiness testbench for an RTL to TLM to RTL return before capture.
// =============================================================================
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <systemc>

#include "Vg2b_probe.h"
#include "return_path.hpp"

class Check final : public sc_core::sc_module {
public:
    sc_core::sc_in<bool> clk_i{"clk_i"};
    sc_core::sc_out<bool> rst_no{"rst_no"};
    sc_core::sc_in<sc_dt::sc_uint<32>> captured_address_i{"captured_address_i"};
    sc_core::sc_in<sc_dt::sc_uint<32>> captured_data_i{"captured_data_i"};
    sc_core::sc_in<bool> captured_valid_i{"captured_valid_i"};
    bool passed = false;

    Check(sc_core::sc_module_name name, std::uint32_t base, bool wrong_expectation)
        : sc_module(name), base_(base), wrong_expectation_(wrong_expectation) {
        SC_THREAD(run);
    }

private:
    std::uint32_t base_;
    bool wrong_expectation_;

    void run() {
        unsigned captures = 0;
        unsigned resets = 0;
        unsigned different_pairs = 0;
        unsigned wraps = 0;
        unsigned in_epoch = 0;
        std::uint32_t previous = 0;
        std::uint32_t previous_address = 0;
        for (unsigned cycle = 0; cycle < 224; ++cycle) {
            const bool reset_n = !(cycle < 3 || (cycle >= 111 && cycle < 114));
            rst_no.write(reset_n);
            wait(clk_i.posedge_event());
            // Only settle observation of the captured flop. This cannot fix
            // data that was absent or stale at the actual RTL capture edge.
            for (unsigned d = 0; d < 6; ++d) wait(sc_core::SC_ZERO_TIME);
            if (!reset_n) {
                ++resets;
                in_epoch = 0;
                if (captured_valid_i.read()) {
                    std::cerr << "CAPTURE_MISMATCH reset-valid cycle=" << cycle << '\n';
                    sc_core::sc_stop();
                    return;
                }
            } else {
                const std::uint32_t address = base_ + 4U * in_epoch;
                const std::uint32_t golden = address ^ 0xa55a39c3U;
                if (in_epoch && golden == previous) {
                    std::cerr << "PATTERN_FAILURE stale and fresh could agree\n";
                    sc_core::sc_stop();
                    return;
                }
                if (in_epoch) ++different_pairs;
                previous = golden;
                const auto expected = golden ^ (wrong_expectation_ && captures == 5 ? 1U : 0U);
                const auto got_address = captured_address_i.read().to_uint();
                const auto got_data = captured_data_i.read().to_uint();
                std::cout << "CAPTURE cycle=" << cycle << " address=" << got_address
                          << " data=" << got_data << " expected=" << expected
                          << " time=" << sc_core::sc_time_stamp() << '\n';
                if (!captured_valid_i.read() || got_address != address || got_data != expected) {
                    std::cerr << "CAPTURE_MISMATCH cycle=" << cycle << " address=" << got_address
                              << " expected_address=" << address << " data=" << got_data
                              << " expected=" << expected << '\n';
                    sc_core::sc_stop();
                    return;
                }
                if (in_epoch && got_address < previous_address) ++wraps;
                previous_address = got_address;
                ++captures;
                ++in_epoch;
            }
            if (cycle != 223) wait(clk_i.negedge_event());
        }
        passed = captures == 218 && resets == 6 && different_pairs == 216
                 && (base_ != 0xffffff00U || wraps == 2);
        std::cout << (passed ? "G2B_PASS" : "COVERAGE_FAILURE")
                  << " edges=224 captures=" << captures << " reset_edges=" << resets
                  << " different_pairs=" << different_pairs
                  << " wraps=" << wraps
                  << " time=" << sc_core::sc_time_stamp() << '\n';
        sc_core::sc_stop();
    }
};

int sc_main(int argc, char** argv) {
    bool reverse = false, stale = false, skip = false, constant = false;
    bool unbound = false, wrong = false;
    std::uint32_t base = 0;
    try {
        for (int i = 1; i < argc; ++i) {
            const std::string arg(argv[i]);
            if (arg == "--reverse-order") reverse = true;
            else if (arg == "--stale-response") stale = true;
            else if (arg == "--skip-update") skip = true;
            else if (arg == "--constant-return") constant = true;
            else if (arg == "--unbound-return") unbound = true;
            else if (arg == "--wrong-expectation") wrong = true;
            else if (arg == "--base" && i + 1 < argc) {
                const std::string value(argv[++i]);
                std::size_t end = 0;
                const auto parsed = std::stoull(value, &end, 0);
                if (end != value.size() || parsed > UINT32_MAX || (parsed & 3U))
                    throw std::invalid_argument("base must be aligned uint32");
                base = static_cast<std::uint32_t>(parsed);
            } else throw std::invalid_argument("unknown argument: " + arg);
        }
    } catch (const std::exception& error) {
        std::cerr << "ARGUMENT_ERROR " << error.what() << '\n';
        return 2;
    }
    std::cout << "SystemC=" << sc_core::sc_version() << '\n';
    sc_core::sc_clock clock("clock", sc_core::sc_time(40, sc_core::SC_NS), 0.5,
                            sc_core::sc_time(20, sc_core::SC_NS), true);
    sc_core::sc_signal<bool> reset_n("reset_n"), read("read"), valid("valid");
    sc_core::sc_signal<sc_dt::sc_uint<32>> base_signal("base"), address("address"),
        response("response"), zero_response("zero_response"), captured_address("captured_address"),
        captured_data("captured_data");
    base_signal.write(base);
    zero_response.write(0);
    std::unique_ptr<Vg2b_probe> rtl;
    std::unique_ptr<ReadTarget> target;
    std::unique_ptr<ReturnPath> bridge;
    if (reverse) {
        bridge = std::make_unique<ReturnPath>("bridge", stale, skip);
        target = std::make_unique<ReadTarget>("target");
        rtl = std::make_unique<Vg2b_probe>("rtl");
    } else {
        rtl = std::make_unique<Vg2b_probe>("rtl");
        target = std::make_unique<ReadTarget>("target");
        bridge = std::make_unique<ReturnPath>("bridge", stale, skip);
    }
    Check check("check", base, wrong);
    rtl->clk_i(clock);
    rtl->rst_ni(reset_n);
    rtl->base_i(base_signal);
    if (!unbound) rtl->rdata_i(constant ? zero_response : response);
    rtl->address_o(address);
    rtl->read_o(read);
    rtl->captured_address_o(captured_address);
    rtl->captured_data_o(captured_data);
    rtl->captured_valid_o(valid);
    bridge->address_i(address);
    bridge->read_i(read);
    bridge->rdata_o(response);
    bridge->socket.bind(target->socket);
    check.clk_i(clock);
    check.rst_no(reset_n);
    check.captured_address_i(captured_address);
    check.captured_data_i(captured_data);
    check.captured_valid_i(valid);
    try {
        sc_core::sc_start(sc_core::sc_time(9000, sc_core::SC_NS));
    } catch (const sc_core::sc_report& report) {
        std::cerr << (unbound && report.get_id() == 109 ? "ELABORATION_ERROR " : "SYSTEMC_ERROR ")
                  << report.what() << '\n';
        return 1;
    }
    rtl->final();
    std::cout << "target_reads=" << target->calls << '\n';
    return check.passed && !bridge->failed ? 0 : 1;
}
