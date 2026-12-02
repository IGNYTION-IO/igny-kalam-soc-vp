// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-13
// Description : Readiness testbench: one Verilated fixture beside a SystemC stand-in.
// =============================================================================
#include <cstdint>
#include <iostream>
#include <string>
#include <systemc>

#include "Vg2_probe.h"
#include "cx_standin.hpp"

class Stimulus final : public sc_core::sc_module {
public:
    sc_core::sc_in<bool> clk_i{"clk_i"};
    sc_core::sc_out<bool> rst_no{"rst_no"};
    sc_core::sc_out<bool> enable_o{"enable_o"};
    sc_core::sc_in<sc_dt::sc_uint<8>> rtl_value_i{"rtl_value_i"};
    sc_core::sc_in<sc_dt::sc_uint<8>> cx_value_i{"cx_value_i"};
    bool passed = false;

    Stimulus(sc_core::sc_module_name name, std::uint32_t seed, bool wrong_expectation)
        : sc_module(name), state_(seed), wrong_expectation_(wrong_expectation) {
        SC_THREAD(run);
    }

private:
    std::uint32_t state_;
    bool wrong_expectation_;

    void run() {
        unsigned expected = 0;
        unsigned resets = 0;
        unsigned enabled = 0;
        unsigned holds = 0;
        unsigned wraps = 0;
        for (unsigned i = 0; i < 640; ++i) {
            const bool reset_n = !(i < 3 || (i >= 317 && i < 320));
            state_ = 1664525U * state_ + 1013904223U;
            const bool enable = (state_ >> 28) != 0;
            rst_no.write(reset_n);
            enable_o.write(enable);
            wait(clk_i.posedge_event());
            if (!reset_n) {
                expected = 0;
                ++resets;
            } else if (enable) {
                if (expected == 255) ++wraps;
                expected = (expected + 1) & 255;
                ++enabled;
            } else {
                ++holds;
            }
            // Sample after delta-cycle settling, before any following clock edge.
            wait(1, sc_core::SC_NS);
            const unsigned observed_rtl = rtl_value_i.read().to_uint();
            const unsigned observed_cx = cx_value_i.read().to_uint();
            const unsigned golden = expected + (wrong_expectation_ && i == 16 ? 1 : 0);
            if (observed_rtl != observed_cx || observed_rtl != golden) {
                std::cerr << "MISMATCH edge=" << i << " time=" << sc_core::sc_time_stamp()
                          << " rtl=" << observed_rtl << " cx=" << observed_cx
                          << " expected=" << golden << '\n';
                sc_core::sc_stop();
                return;
            }
            if (i != 639) wait(clk_i.negedge_event());
        }
        passed = resets == 6 && enabled > 500 && holds > 0 && wraps >= 2;
        std::cout << (passed ? "G2_PASS" : "COVERAGE_FAILURE")
                  << " edges=640 resets=" << resets << " enabled=" << enabled
                  << " holds=" << holds << " wraps=" << wraps
                  << " time=" << sc_core::sc_time_stamp() << '\n';
        sc_core::sc_stop();
    }
};

int sc_main(int argc, char** argv) {
    bool inject_mismatch = false;
    bool wrong_expectation = false;
    std::uint32_t seed = 1;
    for (int i = 1; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg == "--inject-mismatch") inject_mismatch = true;
        else if (arg == "--wrong-expectation") wrong_expectation = true;
        else if (arg == "--seed" && i + 1 < argc) seed = std::stoul(argv[++i]);
        else {
            std::cerr << "unknown argument: " << arg << '\n';
            return 2;
        }
    }
    std::cout << "SystemC=" << sc_core::sc_version() << '\n';
    sc_core::sc_clock clock("clock", sc_core::sc_time(40, sc_core::SC_NS), 0.5,
                            sc_core::sc_time(20, sc_core::SC_NS), true);
    sc_core::sc_signal<bool> reset_n("reset_n"), enable("enable");
    sc_core::sc_signal<sc_dt::sc_uint<8>> rtl_value("rtl_value"), cx_value("cx_value");
    Vg2_probe rtl("rtl");
    CxStandin cx("cx", inject_mismatch);
    Stimulus stimulus("stimulus", seed, wrong_expectation);
    rtl.clk_i(clock);
    cx.clk_i(clock);
    stimulus.clk_i(clock);
    rtl.rst_ni(reset_n);
    cx.rst_ni(reset_n);
    stimulus.rst_no(reset_n);
    rtl.enable_i(enable);
    cx.enable_i(enable);
    stimulus.enable_o(enable);
    rtl.value_o(rtl_value);
    cx.value_o(cx_value);
    stimulus.rtl_value_i(rtl_value);
    stimulus.cx_value_i(cx_value);
    sc_core::sc_start(sc_core::sc_time(26000, sc_core::SC_NS));
    rtl.final();
    return stimulus.passed ? 0 : 1;
}
