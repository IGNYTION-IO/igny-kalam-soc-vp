// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-12-02
// Description : Owner-driven debug session tests with the real platform.
// =============================================================================
#include <kalam/platform/debug_session.hpp>
#include <cci/utils/broker.h>
#include <iostream>
#include <sstream>

namespace P = kalam::platform;
namespace R = riscv::debug;
using P::session_phase;
using P::session_completion;

void check(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }
struct stops final : R::stop_sink {
    std::vector<R::stop_record> records;
    bool refuse_terminal = false;
    void stopped(const R::stop_record& record) override {
        records.push_back(record);
        if (refuse_terminal && record.terminal) throw std::runtime_error("stop callback failed");
    }
};

template<class F>
void refused(F&& f) {
    try { f(); } catch (const std::invalid_argument&) { return; } catch (const std::logic_error&) { return; }
    throw std::runtime_error("session should have refused operation");
}

int sc_main(int argc, char** argv) try {
    check(argc == 2, "provide a test case");
    const std::string test = argv[1];
    cci::cci_register_broker(new cci_utils::broker("platform session test"));
    std::ostringstream output;
    stops sink;
    if (test == "quantum") {
        auto broker = cci::cci_get_global_broker(cci::cci_originator("test"));
        broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(16u));
        try {
            P::debug_session::make({kalam::cpu::rung::lt, 8, true, {}}, output);
        } catch (const kalam::cpu::debug::error& e) {
            check(e.kind() == kalam::cpu::debug::error_kind::capability, "wrong quantum refusal");
            return 0;
        }
        throw std::runtime_error("debug session unexpectedly accepted quantum 16");
    }
    refused([&] { P::debug_session::make({kalam::cpu::rung::ut, 0, true, {}}, output); });
    const bool exit = test == "ut" || test == "lt" || test == "sink_failure";
    const bool attach = test != "budget";
    auto session = P::debug_session::make(
        {test == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, 10, attach,
         P::debug_endpoint{"127.0.0.1", 12345}}, output);
    refused([&] { P::debug_session::make({kalam::cpu::rung::lt, 8, true, {}}, output); });
    check(session->report().phase == session_phase::configured &&
          session->report().endpoint->port == 12345 && !session->report().stop,
          "configured session reports supplied endpoint without a fake stop");
    refused([&] { session->advance(sink); });
    refused([&] { session->stage_imem({}); });
    refused([&] { session->stage_imem({{2, 0}}); });
    // LUI simctl page, LUI x2 high EXIT value, ADDI low bits, SW EXIT.
    if (exit) session->stage_imem({{0, 0x200010b7}, {4, 0x80000137},
                                  {8, 0x1ab10113}, {12, 0xf020a223}});
    else session->stage_imem({{0, test == "failure" ? 0x200002b7u : 0x0000006fu},
                              {4, 0x3002a303}});
    refused([&] { session->stage_imem({{0, 0x13}}); });
    check(session->report().phase == session_phase::staged, "staging has its own phase");
    auto drive = [&] {
        for (unsigned i = 0; i != 32; ++i) {
            session->advance(sink);
            const auto report = session->report();
            if (report.phase != session_phase::running) return report;
        }
        throw std::runtime_error("no stop within the cycle budget");
    };
    if (attach) {
        auto paused = drive();
        check(paused.phase == session_phase::parked && paused.stop &&
              paused.stop->reason == R::stop_kind::attach && paused.cpu->cycles == 5 &&
              sink.records.size() == 1, "attach publishes once after boot at the settled gate");
        const auto before = sc_core::sc_time_stamp();
        session->advance(sink);
        check(sink.records.size() == 1 && sc_core::sc_time_stamp() == before,
              "parked polling cannot duplicate a stop or advance time");
        const auto resumed = session->target().resume(paused.stop->state, {{1, R::run_kind::continue_run, {}}});
        check(std::holds_alternative<R::accepted>(resumed), "target did not accept resume");
    }
    if (test == "sink_failure") {
        sink.refuse_terminal = true;
        bool callback_failed = false;
        try {
            drive();
        } catch (const std::runtime_error& e) {
            check(std::string(e.what()) == "stop callback failed", "unexpected callback exception");
            callback_failed = true;
        }
        check(callback_failed, "caller receives the stop callback failure");
    } else {
        drive();
    }
    const auto done = session->report();
    check(done.phase == session_phase::finished && done.stop && done.stop->terminal && done.cpu &&
          sink.records.size() == (attach ? 2u : 1u), "terminal stop is dispatched exactly once");
    if (exit) {
        check(done.completion == session_completion::exited && done.stop->exit_value == 0x800001ab &&
              done.cpu->cycles == 9 && done.cpu->retired == 4,
              "real full-width EXIT and final retirement are reported");
    } else if (test == "budget") {
        check(done.completion == session_completion::budget && !done.stop->exit_value &&
              done.cpu->cycles == 10 && done.cpu->retired == 5, "budget is preserved and has no EXIT code");
    } else {
        check(done.completion == session_completion::failed && !done.stop->exit_value &&
              done.cpu->cycles == 6 && done.cpu->registers->pc == 4 &&
              done.detail.find("IP_NOT_IMPLEMENTED") != std::string::npos,
              "failed access has a diagnostic and the last settled registers");
    }
    refused([&] { session->advance(sink); });
    std::cout << "DEBUG_SESSION_PASS " << test << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "DEBUG_SESSION_ASSERT " << e.what() << '\n';
    return 1;
}
