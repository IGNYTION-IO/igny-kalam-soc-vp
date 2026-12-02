// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-27
// Description : KSB pin adapter test bench.
// =============================================================================
#include <kalam/adapters/ksb_pins.hpp>
#include <kalam/ip/gpio/gpio_views.hpp>
#include <kalam/regs/generated/banks.hpp>
#include <iostream>
#include <string>

using namespace sc_core;
using namespace kalam::ip;

struct testbench : sc_module {
    sc_clock clock;
    sc_signal<bool> reset{"reset"}, hold{"hold"}, halt{"halt"}, re{"re"}, we{"we"};
    sc_signal<sc_dt::sc_uint<32>> address{"address"}, wdata{"wdata"}, rdata{"rdata"};
    sc_signal<sc_dt::sc_uint<4>> be{"be"};
    scripted_control frame{{false, false, false}};
    sticky_fault_sink faults;
    std::string mode;
    gpio::lt target;
    kalam::adapters::ksb_pins bridge;
    bool passed = false;
    testbench(sc_module_name name, std::string which)
        : sc_module(name), clock("clock", sc_time(40, SC_NS), 0.5, sc_time(which == "phase" ? 20 : 40, SC_NS), true),
          mode(std::move(which)), target("gpio", kalam::regs::generated::soc_gpio0,
          {KALAM_CONFIG_LABEL, KALAM_CONFIG_HASH, false}, frame, faults, sc_time(40, SC_NS)),
          bridge("bridge", target, frame, faults, sc_time(40, SC_NS),
                 [this](std::uint32_t address) {
                     auto r = kalam::adapters::register_reader(target.functional_core().registers())(address);
                     if (mode == "peek_mismatch") r.rdata ^= 1;
                     if (mode == "peek_refused") { r.outcome = access_outcome::blocked; r.code = "private-peek"; r.question = "private-question"; }
                     if (mode == "peek_throw") throw std::runtime_error("private pure-reader fault");
                     return r;
                 }) {
        if (mode != "reset") frame.set_from(1, {true, mode == "hold", false});
        if (mode == "unpublished") frame.publish_through(0);
        bridge.clk(clock); bridge.rst_n(reset); bridge.boot_hold(hold); bridge.halted(halt);
        bridge.ksb_addr(address); bridge.ksb_re(re); bridge.ksb_we(we);
        bridge.ksb_be(be); bridge.ksb_wdata(wdata); bridge.ksb_rdata(rdata);
        SC_THREAD(run);
    }
    void run() {
        wait(41, SC_NS);
        reset.write(mode != "reset" && mode != "control_mismatch");
        hold.write(mode == "hold"); halt.write(mode == "halt");
        be.write(mode == "partial" ? 1 : 15);
        we.write(mode != "peek_mismatch" && mode != "peek_refused" && mode != "peek_throw");
        re.write(mode == "both" || mode == "peek_mismatch" || mode == "peek_refused" || mode == "peek_throw");
        address.write(mode == "unaligned" ? 2 : 0); wdata.write(0x5a);
        wait(29, SC_NS);
        if (mode == "changed") wdata.write(0x5b);
        wait(9, SC_NS);
        const bool before = target.functional_core().registers().peek(0).value == 0;
        wait(2, SC_NS);
        const bool after = target.functional_core().registers().peek(0).value == 0x5a;
        if (mode == "write") passed = before && after && faults.empty() && bridge.stats.transports == 1;
        else {
            std::string code = "ksb-protocol";
            if (mode == "partial") code = "ksb-target-response";
            if (mode == "unaligned") code = "ksb-word-address";
            if (mode == "changed") code = "ksb-request-changed";
            if (mode == "peek_mismatch") code = "ksb-peek-mismatch";
            if (mode == "peek_refused") code = "ksb-peek-refused";
            if (mode == "control_mismatch" || mode == "unpublished" || mode == "phase" || mode == "peek_throw") code = "ksb-framework";
            const auto transports = (mode == "partial" || mode == "changed" || mode == "peek_mismatch") ? 1u : 0u;
            passed = bridge.failed() && bridge.failure_code() == code && !faults.empty() && bridge.stats.transports == transports;
            if (mode == "peek_refused") passed = passed && faults.first() && faults.first()->detail.find("private-question") != std::string::npos;
            if (!passed) std::cerr << "KSB_ASSERT refusal expected=" << code << " actual=" << bridge.failure_code()
                                   << " calls=" << bridge.stats.transports << '\n';
        }
        if (!passed) std::cerr << "KSB_ASSERT closing-edge GPIO write before=" << before << " after=" << after << '\n';
        sc_stop();
    }
};

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam pin test broker"));
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    testbench bench("bench", argc == 2 ? argv[1] : "write");
    sc_start(120, SC_NS);
    if (bench.passed) std::cout << "KSB_PINS_PASS\n";
    return bench.passed ? 0 : 1;
}
