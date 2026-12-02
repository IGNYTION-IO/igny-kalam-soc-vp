// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-27
// Description : Wrapper test bench: view selection and refusals.
// =============================================================================
#include "probe_wrapper.hpp"
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>

namespace {
using byte = sc_dt::sc_uint<8>;
using word = sc_dt::sc_uint<64>;
using probe = kalam::rtl::probe_wrapper;

struct fixture : sc_core::sc_module {
    sc_core::sc_clock clock{"clock", sc_core::sc_time(40, sc_core::SC_NS), 0.5,
                             sc_core::sc_time(20, sc_core::SC_NS), true};
    sc_core::sc_signal<bool> reset_n{"reset_n"}, enable{"enable"};
    sc_core::sc_signal<byte> step{"step"}, left_value{"left_value"}, right_value{"right_value"};
    sc_core::sc_signal<word> left_echo{"left_echo"}, right_echo{"right_echo"};
    std::unique_ptr<probe> left, right;
    bool passed = false;
    bool wrong_expected;
    fixture(sc_core::sc_module_name name, bool reverse, bool wrong)
        : sc_module(name), wrong_expected(wrong) {
        auto make_left = [&] { left = std::make_unique<probe>("left"); };
        auto make_right = [&] { right = std::make_unique<probe>("right"); };
        if (reverse) { make_right(); make_left(); } else { make_left(); make_right(); }
        for (auto* module : {left.get(), right.get()}) {
            module->clk_i(clock); module->rst_ni(reset_n);
            module->enable_i(enable); module->step_i(step);
        }
        left->value_o(left_value); right->value_o(right_value);
        left->echo_o(left_echo); right->echo_o(right_echo);
        SC_THREAD(run);
    }
    void settle() { for (unsigned i = 0; i < 12; ++i) wait(sc_core::SC_ZERO_TIME); }
    void run() {
        unsigned golden_left = 0, golden_right = 0, resets = 0, holds = 0, active = 0;
        const bool left_student = left->view.get_value() == "student";
        const bool right_student = right->view.get_value() == "student";
        for (unsigned cycle = 0; cycle < 320; ++cycle) {
            const bool reset = cycle < 3 || (cycle >= 153 && cycle < 156);
            const bool run = cycle % 5 != 0;
            const unsigned amount = (cycle * 37 + 0x81) & 255;
            reset_n.write(!reset); enable.write(run); step.write(amount);
            settle();
            const auto repeated = std::uint64_t(amount) * UINT64_C(0x0101010101010101);
            if (left_echo.read().to_uint64() != repeated || right_echo.read().to_uint64() != repeated
                || left_value.read().to_uint() != golden_left || right_value.read().to_uint() != golden_right) {
                std::cerr << "WRAPPER_MISMATCH before_edge cycle=" << cycle << '\n';
                sc_core::sc_stop(); return;
            }
            wait(clock.posedge_event());
            const auto edge_time = sc_core::sc_time_stamp();
            if (reset) { golden_left = golden_right = 0; ++resets; }
            else if (run) {
                golden_left = (golden_left + amount + unsigned(left_student)) & 255;
                golden_right = (golden_right + amount + unsigned(right_student)) & 255;
                ++active;
            } else ++holds;
            settle();
            const auto expected = golden_left ^ unsigned(wrong_expected && cycle == 11);
            if (left_value.read().to_uint() != expected || right_value.read().to_uint() != golden_right
                || sc_core::sc_time_stamp() != edge_time) {
                std::cerr << "WRAPPER_MISMATCH closing_edge cycle=" << cycle
                          << " left=" << left_value.read() << " expected=" << expected
                          << " right=" << right_value.read() << " expected_right=" << golden_right << '\n';
                sc_core::sc_stop(); return;
            }
            if (cycle != 319) wait(clock.negedge_event());
        }
        passed = resets == 6 && holds > 50 && active > 240;
        std::cout << (passed ? "RTL_WRAPPER_PASS" : "COVERAGE_FAILURE")
                  << " left=" << left->view.get_value() << " right=" << right->view.get_value()
                  << " edges=320 resets=" << resets << " holds=" << holds << " active=" << active
                  << " time=" << sc_core::sc_time_stamp() << '\n';
        sc_core::sc_stop();
    }
};
}

int sc_main(int argc, char** argv) {
    try {
        const std::string mode = argc == 2 ? argv[1] : "default";
        cci::cci_register_broker(new cci_utils::broker("Kalam RTL broker"));
        auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
        auto set = [&](const char* name, const char* value) { broker.set_preset_cci_value(name, cci::cci_value(std::string(value))); };
        if (mode == "student") { set("soc.left.view", "student"); set("soc.right.view", "student"); }
        else if (mode == "mixed" || mode == "reversed") set("soc.right.view", "student");
        else if (mode == "unknown") set("soc.left.view", "rtl");
        else if (mode == "typo") set("soc.left.veiw", "student");
        else if (mode == "model_only") set("soc.left.quantum_cycles", "1");
        else if (mode != "default" && mode != "late_view" && mode != "wrong_expected")
            throw std::invalid_argument("unknown fixture argument");
        fixture soc("soc", mode == "reversed", mode == "wrong_expected");
        if (mode == "late_view") {
            // Structural source selection cannot change after its native child is built.
            soc.left->view.set_value("student");
            std::cerr << "LATE_VIEW_GUARD_MISSING\n";
            return 1;
        }
        sc_core::sc_start(13, sc_core::SC_US);
        return soc.passed ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << " time=" << sc_core::sc_time_stamp() << '\n';
        return 2;
    }
}
