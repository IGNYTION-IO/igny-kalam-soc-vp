// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-30
// Description : CPU debug gates over real memory, decoder, counters and simctl.
// =============================================================================
#include <kalam/platform/decoded_platform.hpp>
#include <cci/utils/broker.h>
#include <chrono>
#include <iostream>
#include <sstream>
#include <thread>

namespace C = kalam::cpu;
namespace P = kalam::platform;
using C::debug::stop_reason;

static void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
template<class F>
static void refs(F&& fn, C::debug::error_kind kind) {
    try { fn(); } catch (const C::debug::error& e) {
        check(e.kind() == kind, "unexpected refusal kind");
        return;
    }
    throw std::runtime_error("expected debug refusal");
}
static void drain() {
    for (unsigned i = 0; sc_core::sc_pending_activity_at_current_time(); ++i) {
        check(i < 64, "bounded current-time drain");
        const auto time = sc_core::sc_time_stamp();
        sc_core::sc_start(sc_core::SC_ZERO_TIME);
        check(time == sc_core::sc_time_stamp(), "drain preserves model time");
    }
}
struct peer : sc_core::sc_module {
    sc_core::sc_event event;
    unsigned seen = 0;
    SC_HAS_PROCESS(peer);
    explicit peer(sc_core::sc_module_name name) : sc_module(name) {
        SC_METHOD(on_event);
        sensitive << event;
        dont_initialize();
    }
    void on_event() {
        ++seen;
        if (seen % 3 != 0) event.notify(sc_core::SC_ZERO_TIME);
    }
};
int sc_main(int argc, char** argv) try {
    check(argc == 3, "choose UT/LT and scenario");
    const bool ut = std::string(argv[1]) == "ut";
    const std::string scenario = argv[2];
    const bool hold = scenario == "hold_plain" || scenario == "hold_gate";
    const bool plain = scenario == "plain" || scenario == "hold_plain";
    cci::cci_register_broker(new cci_utils::broker("CPU debug gate proof"));
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
    if (scenario == "bad_quantum")
        broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(16u));
    broker.set_preset_cci_value("soc.cpu0.trace_tx", cci::cci_value(true));
    std::ostringstream console, trace;
    P::decoded_platform soc("soc", ut ? C::rung::ut : C::rung::lt, console);
    peer other("peer");
    // LUI DMEM, ADDI x2=65, SB x2,1(x1), LBU x3,1(x1), LUI simctl,
    // SW x3 to PUTC, SW x0 to EXIT. All bytes are supplied locally by this test.
    if (hold) {
        soc.loader.stage({{0, 0x00100093}, {4, 0x00100073}});
        soc.domain.schedule(soc.domain.period() * 10, true, true);
        soc.domain.schedule(soc.domain.period() * 14, true, false);
    } else if (scenario == "revisit") {
        soc.loader.stage({{0,0x0000006f}});
    } else if (scenario == "halt_reset") {
        soc.loader.stage({{0, 0x00100073}});
        soc.domain.schedule(soc.domain.period() * 5, true, true);
        soc.domain.schedule(soc.domain.period() * 8, false, false);
        soc.domain.schedule(soc.domain.period() * 11, true, false);
    } else soc.loader.stage({{0,0x100000b7},{4,0x04100113},
                              {8,scenario == "ranges" ? 0x0020a023u : 0x002080a3u},{12,0x0010c183},
                      {16,0x20001237},{20,0xf0322023},{24,0xf0022223}});
    soc.cpu0.set_trace_stream(&trace);
    soc.cpu0.run_cycles(hold ? 30 : scenario == "revisit" ? 7 : 18);
    unsigned previews = 0;
    if (!plain) {
        auto enable = [&] {
            soc.cpu0.enable_debug_gate([&](std::uint32_t pc) -> std::optional<std::uint32_t> {
                ++previews;
                const auto& memory = soc.imem_core();
                if (!memory.ready() || (scenario == "fetch_failure" && pc == 8)) return std::nullopt;
                return memory.word((pc % memory.size_bytes()) / 4);
            }, (scenario == "interactive" || scenario == "neutral" || scenario == "ranges" || scenario == "revisit"), [&] { return soc.domain.exit_code(); });
        };
        if (scenario == "bad_quantum") {
            refs(enable, C::debug::error_kind::capability);
            std::cout << "DEBUG_GATE_PASS refused quantum\n";
            return 0;
        }
        enable();
        refs([&] { soc.cpu0.inspect(); }, C::debug::error_kind::not_ready);
    }
    // At the first store's opening edge, leave real same-time peer activity queued
    // behind the CPU pause. The CPU owner must see all three peer deltas first.
    if (!plain) soc.domain.attach([&](auto edge, const auto&) {
        if (edge == 7 && other.seen == 0 && !other.event.triggered()) other.event.notify(sc_core::SC_ZERO_TIME);
    });
    if (scenario == "settle_failure") soc.domain.attach([](auto edge, const auto&) {
        if (edge == 8) throw std::runtime_error("injected closing edge failure");
    });
    sc_core::sc_start();
    unsigned stops = 0;
    bool checked_pending = false;
    C::debug::token old_epoch{};
    while (!soc.cpu0.result().done) {
        const auto arrival = soc.cpu0.at_gate();
        check(arrival && !arrival->terminal && arrival->cycle == soc.cpu0.result().cycles,
              "the existing CPU thread must park at every logical cycle");
        if (arrival->cycle == 7 && sc_core::sc_pending_activity_at_current_time()) {
            refs([&] { soc.cpu0.prepare_gate(); }, C::debug::error_kind::busy);
            checked_pending = true;
        }
        drain();
        soc.domain.settle(arrival->cycle);
        drain();
        auto stopped = soc.cpu0.prepare_gate();
        if (scenario == "ready_edit" && (arrival->cycle == 1 || arrival->cycle == 4)) {
            check(!stopped, "control probe requires an already ready gate");
            std::thread worker([&] { soc.cpu0.request_halt_all(); });
            worker.join();
            stopped = soc.cpu0.release_gate();
            check(stopped && stopped->reason == stop_reason::interrupt,
                  "interrupt must stop an already ready gate");
        }
        if (arrival->cycle == 7) check(other.seen == 3, "CPU gate precedes release until all peer deltas drain");
        while (stopped) {
            const auto snapshot = soc.cpu0.inspect();
            check(snapshot.state == stopped->state && snapshot.registers.has_value() &&
                  snapshot.cycles == arrival->cycle && snapshot.settled_edge == arrival->cycle &&
                  snapshot.ticks == sc_core::sc_time_stamp().value() && !snapshot.terminal,
                  "inspect copies the settled stop and its token");
            refs([&] { soc.cpu0.release_gate(); }, C::debug::error_kind::busy);
            auto token = snapshot.state;
            if (hold) {
                check(snapshot.reason == stop_reason::target_halt && snapshot.cause == C::halt_reason::ebreak &&
                      snapshot.registers->pc == 4 && snapshot.registers->x[1] == 1,
                      "scheduled hold must restart and report both EBREAK visits");
                if (stops == 0) old_epoch = token;
                else check(stops == 1 && token.epoch != old_epoch.epoch && snapshot.cycles == 18,
                           "hold establishes a new epoch and re-arms architectural halt");
            } else if (scenario == "ranges") {
                if (stops == 0) {
                    check(snapshot.reason == stop_reason::attach, "range test starts at attach");
                    token = soc.cpu0.insert_point(token, {C::debug::point_kind::write, 0x10000003, 1});
                    token = soc.cpu0.insert_point(token, {C::debug::point_kind::write, 0x10000001, 1});
                } else {
                    check(stops == 1 && snapshot.reason == stop_reason::write_watch &&
                          snapshot.address == 0x10000001 && snapshot.registers->pc == 8,
                          "multi-byte access reports lowest watched byte and write point ignores loads");
                }
            } else if (scenario == "revisit") {
                if (stops == 0) {
                    check(snapshot.reason == stop_reason::attach, "loop starts at attach");
                    token = soc.cpu0.insert_point(token, {C::debug::point_kind::execute, 0, 4});
                } else {
                    check(snapshot.reason == stop_reason::execute && snapshot.registers->pc == 0 &&
                          snapshot.retired == stops - 1, "new visit to the same PC checks execute point again");
                }
            } else if (scenario == "ready_edit") {
                auto regs = *snapshot.registers;
                regs.x[1] = 1;
                refs([&] { soc.cpu0.write_registers(token, regs); }, C::debug::error_kind::not_ready);
                refs([&] { soc.cpu0.resume(token, C::debug::run_mode::continue_run, 4); },
                     C::debug::error_kind::not_ready);
                check(soc.cpu0.inspect().state == token, "reset or hold refusal leaves state unchanged");
            } else if (scenario == "halt_reset") {
                check(snapshot.reason == stop_reason::target_halt && snapshot.halted &&
                      snapshot.registers->pc == 0 && snapshot.retired == 0,
                      "architectural halt is reported independently of debug pause");
                if (stops == 0) {
                    check(snapshot.cause == C::halt_reason::ebreak && snapshot.cycles == 6,
                          "EBREAK is fetched once and reports the next settled boundary");
                    old_epoch = token;
                } else {
                    check(stops == 1 && snapshot.cause == C::halt_reason::illegal && snapshot.cycles == 16 &&
                          token.epoch != old_epoch.epoch,
                          "chip reset clears the halt and advances the epoch");
                    refs([&] { soc.cpu0.resume(old_epoch, C::debug::run_mode::continue_run); },
                         C::debug::error_kind::stale);
                }
                refs([&] { soc.cpu0.resume(token, C::debug::run_mode::single_step); }, C::debug::error_kind::capability);
                refs([&] { soc.cpu0.resume(token, C::debug::run_mode::continue_run, 4); },
                     C::debug::error_kind::capability);
                refs([&] { soc.cpu0.write_registers(token, *snapshot.registers); }, C::debug::error_kind::capability);
            } else if (scenario == "neutral") {
                check(snapshot.reason == (stops == 0 ? stop_reason::attach : stop_reason::execute),
                      "neutral stops do not alter execution");
                const auto original = snapshot;
                auto p = C::debug::point{C::debug::point_kind::execute, stops == 0 ? 8u : 0x400u, 4};
                token = soc.cpu0.insert_point(token, p);
                if (stops == 1) token = soc.cpu0.remove_point(token, p);
                std::ostringstream before, after;
                soc.imem_view().write_stats(before);
                unsigned char bytes[4]{};
                tlm::tlm_generic_payload gp;
                gp.set_command(tlm::TLM_READ_COMMAND);
                gp.set_address(snapshot.registers->pc);
                gp.set_data_ptr(bytes);
                gp.set_data_length(4);
                check(soc.cpu0.fetch->transport_dbg(gp) == 4 && soc.clock_hz.get_value() == 25000000,
                      "owner reads real IMEM and CCI while stopped");
                soc.imem_view().write_stats(after);
                check(before.str() == after.str(), "stopped reads leave target statistics unchanged");
                check(soc.cpu0.inspect().registers->x == original.registers->x &&
                      snapshot.ticks == sc_core::sc_time_stamp().value(),
                      "inspection and nonintervening point edits preserve state and time");
                std::this_thread::sleep_for(std::chrono::milliseconds(stops + 1));
            } else if (stops == 0) {
                check(snapshot.reason == stop_reason::attach && snapshot.registers->pc == 0 &&
                      soc.cpu0.result().fetches == 0, "attach precedes first fetch");
                auto regs = *snapshot.registers;
                regs.x[1] = 0xdead; regs.x[0] = 1;
                refs([&] { soc.cpu0.write_registers(token, regs); }, C::debug::error_kind::range);
                check(soc.cpu0.inspect().registers->x[1] == 0, "x0 rejection is atomic");
                regs.x[0] = 0; regs.pc = 2;
                refs([&] { soc.cpu0.write_registers(token, regs); }, C::debug::error_kind::range);
                refs([&] { soc.cpu0.resume(token, C::debug::run_mode::continue_run, 0x100000000ull); },
                     C::debug::error_kind::range);
                regs.pc = 0;
                for (unsigned i = 1; i < 32; ++i) regs.x[i] = 0x100 + i;
                token = soc.cpu0.write_registers(token, regs).state;
                // The external memory notifier advances the epoch without
                // staging a write or coupling it to the later register edit.
                const auto new_token = soc.cpu0.invalidate_preview(token, true);
                check(new_token.epoch != token.epoch, "image replacement establishes a new epoch");
                token = new_token;
                check(soc.cpu0.inspect().registers->x == regs.x, "whole register file round trips");
                refs([&] { soc.cpu0.resume(snapshot.state, C::debug::run_mode::continue_run); }, C::debug::error_kind::stale);
                refs([&] { soc.cpu0.insert_point(token, {C::debug::point_kind::execute, 2, 4}); }, C::debug::error_kind::range);
                refs([&] { soc.cpu0.insert_point(token, {C::debug::point_kind::read, 0xffffffff, 2}); }, C::debug::error_kind::range);
                for (unsigned i = 0; i < 64; ++i)
                    token = soc.cpu0.insert_point(token, {C::debug::point_kind::execute, 0x1000 + i*4, 4});
                auto first = C::debug::point{C::debug::point_kind::execute, 0x1000, 4};
                check(soc.cpu0.insert_point(token, first) == token, "duplicate at capacity is idempotent");
                refs([&] { soc.cpu0.insert_point(token, {C::debug::point_kind::execute, 8, 4}); }, C::debug::error_kind::capacity);
                for (unsigned i = 0; i < 64; ++i)
                    token = soc.cpu0.remove_point(token, {C::debug::point_kind::execute, 0x1000 + i*4, 4});
                token = soc.cpu0.insert_point(token, {C::debug::point_kind::execute, 8, 4});
                token = soc.cpu0.insert_point(token, {C::debug::point_kind::write, 0x10000000, 2});
                token = soc.cpu0.insert_point(token, {C::debug::point_kind::access, 0x10000001, 1});
                token = soc.cpu0.insert_point(token, {C::debug::point_kind::read, 0x10000001, 1});
            } else if (stops == 1) {
                check(snapshot.reason == stop_reason::execute && snapshot.registers->pc == 8 &&
                      soc.cpu0.result().fetches == 2 && previews == 2, "execute point stops before pure preview");
            } else if (stops == 2) {
                check(snapshot.reason == stop_reason::access_watch && snapshot.address == 0x10000001 &&
                      snapshot.registers->pc == 8 && soc.cpu0.result().writes == 0 &&
                      soc.dmem_core().word(0) == 0 && !soc.domain.published(arrival->cycle),
                      "watch stops at original enabled byte before any store or retirement");
                const auto calls = previews;
                token = soc.cpu0.remove_point(token, {C::debug::point_kind::write, 0x10000000, 2});
                check(previews == calls, "point edits preserve the preview");
            } else if (stops == 3) {
                check(snapshot.reason == stop_reason::step && snapshot.registers->pc == 12 &&
                      soc.cpu0.result().writes == 1 && soc.dmem_core().word(0) == 0x4100 &&
                      soc.cpu0.result().fetches == 3 && previews == 3, "step consumes same preview and closes one store");
                std::thread interrupt([&] { soc.cpu0.request_halt_all(); });
                interrupt.join();
            } else if (stops == 4) {
                check(snapshot.reason == stop_reason::interrupt && snapshot.registers->pc == 12,
                      "cross-thread interrupt only latches at the gate");
            } else if (stops == 5) {
                check(snapshot.reason == stop_reason::access_watch && snapshot.registers->pc == 12 &&
                      soc.cpu0.result().reads == 0, "load preview has no read effect");
                auto regs = *snapshot.registers;
                regs.x[1] = 0x10000004;
                token = soc.cpu0.write_registers(token, regs).state;
                const auto calls = previews;
                // A refreshed issue reads a different word, never the abandoned one.
                soc.cpu0.resume(token, C::debug::run_mode::continue_run);
                check(!soc.cpu0.release_gate() && previews == calls + 1, "register edit refreshes pure preview");
                ++stops;
                break;
            } else throw std::runtime_error("unexpected repeated stop");
            const auto cycle = soc.cpu0.result().cycles;
            const auto time = sc_core::sc_time_stamp();
            const auto mode = scenario == "interactive" && stops == 2 ? C::debug::run_mode::single_step : C::debug::run_mode::continue_run;
            soc.cpu0.resume(token, mode);
            refs([&] { soc.cpu0.resume(token, mode); }, C::debug::error_kind::busy);
            check(soc.cpu0.result().cycles == cycle && sc_core::sc_time_stamp() == time &&
                  !sc_core::sc_pending_activity_at_current_time(), "resume only arms, leaving the kernel quiescent");
            ++stops;
            stopped = soc.cpu0.prepare_gate();
            if (scenario == "interactive" && stops == 2)
                check(stopped && stopped->reason == stop_reason::access_watch,
                      "execute point resume must reach the pending watch");
        }
        if (stopped == std::nullopt) check(!soc.cpu0.release_gate(), "ready gate releases");
        refs([&] { soc.cpu0.release_gate(); }, C::debug::error_kind::busy);
        sc_core::sc_start();
    }
    drain();
    const auto& result = soc.cpu0.result();
    if (!plain) {
        const auto terminal = soc.cpu0.prepare_gate();
        check(terminal && terminal->terminal, "terminal completion produces an immutable stop");
        refs([&] { soc.cpu0.resume(terminal->state, C::debug::run_mode::continue_run); }, C::debug::error_kind::terminal);
        if (scenario == "settle_failure") {
            check(terminal->reason == stop_reason::failure && terminal->cycles == 7 &&
                  terminal->retired == 2 && terminal->registers && terminal->registers->pc == 8 &&
                  soc.cpu0.state().pc == 12 && result.cycles == 8,
                  "failed edge snapshot exposes last settled registers and counts");
            std::cout << "DEBUG_GATE_PASS failed settlement\n";
            return 0;
        }
        if (scenario == "revisit") {
            check(terminal->reason == stop_reason::budget && stops == 3 && result.retired == 2,
                  "new visit to the same PC checks execute point again");
            std::cout << "DEBUG_GATE_PASS execute revisit\n";
            return 0;
        }
        if (scenario == "halt_reset") {
            check(terminal->reason == stop_reason::budget && terminal->halted &&
                  terminal->cycles == 18 && result.fetches == 2 && previews == 2 &&
                  !result.stopped && stops == 2, "scheduled chip reset clears IMEM and the next fetch halts again");
            std::cout << "DEBUG_GATE_PASS halt and reset\n";
            return 0;
        }
        if (scenario == "fetch_failure") {
            check(terminal->reason == stop_reason::failure && terminal->cycles == 7 &&
                  result.fetches == 3 && result.writes == 0 && result.retired == 2,
                  "failed admitted fetch is counted once and cannot issue the instruction");
            std::cout << "DEBUG_GATE_PASS fetch failure\n";
            return 0;
        }
        if (hold) {
            check(terminal->reason == stop_reason::budget && stops == 2,
                  "scheduled hold must restart and report both EBREAK visits");
        } else check(terminal->reason == stop_reason::exit && terminal->exit_code == 0,
              "real EXIT reaches terminal snapshot");
        check(checked_pending, "undrained peer guard was exercised");
    }
    if (hold) {
        check(result.error.empty() && !result.stopped && result.cycles == 30 &&
              result.retired == 2 && result.fetches == 4 && soc.cpu0.state().halted &&
              soc.cpu0.state().x[1] == 1 && soc.cpu0.state().pc == 4,
              "scheduled hold must restart and report both EBREAK visits");
        std::cout << "TRACE_BEGIN\n" << trace.str()
                  << result.cycles << ' ' << result.retired << ' ' << result.fetches << ' '
                  << sc_core::sc_time_stamp().value() << "TRACE_END\n";
        std::cout << "DEBUG_GATE_PASS halt and hold\n";
        return 0;
    }
    check(result.error.empty() && result.stopped && result.cycles == 12 && result.retired == 7 &&
          result.fetches == 7 && result.reads == 1 && result.writes == 3, "exact program execution counts");
    check((plain || other.seen == 3) && console.str() == (scenario == "interactive" ? std::string(1, 0) : scenario == "ranges" ? std::string(1, 0) : "A"),
          "console and autonomous peers reflect only the admitted program");
    check(stops == (scenario == "interactive" ? 6u :
                    scenario == "neutral" || scenario == "ranges" || scenario == "ready_edit" ? 2u : 0u),
          "all expected stops reached");
    if (scenario != "interactive") {
        std::cout << "TRACE_BEGIN\n" << trace.str();
        std::cout << result.cycles << ' ' << result.retired << ' ' << result.fetches << ' '
                  << sc_core::sc_time_stamp().value() << ' ' << soc.dmem_core().word(0) << ' '
                  << soc.cpu0.state().pc << ' ' << console.str() << '\n';
        for (const auto reg : soc.cpu0.state().x) std::cout << reg << ' ';
        std::cout << '\n';
        for (auto* value : {&soc.imem_view(), &soc.dmem_view(), &soc.peripheral_view("soc.cnt0"),
                            &soc.peripheral_view("soc.gpio0"), &soc.peripheral_view("soc.simctl0")}) {
            value->write_stats(std::cout);
            std::cout << '\n';
        }
        for (const auto& event : soc.console.events()) std::cout << unsigned(event.value) << '@' << event.at.value() << '\n';
        for (const auto& event : soc.exit.events()) std::cout << event.value << '@' << event.at.value() << '\n';
        std::cout << "TRACE_END\n";
    }
    std::cout << "DEBUG_GATE_PASS " << scenario << " previews=" << previews << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "DEBUG_GATE_ASSERT " << e.what() << '\n';
    return 1;
}
