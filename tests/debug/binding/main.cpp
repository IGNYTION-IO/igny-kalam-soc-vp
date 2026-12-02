// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-12-01
// Description : Verify the binding against the real CPU gate at UT and LT.
// =============================================================================
#include <kalam/debug/binding.hpp>
#include <kalam/platform/decoded_platform.hpp>
#include <cci/utils/broker.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace kd = kalam::debug;
namespace rsp = riscv::debug;
namespace sc = sc_core;

static void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
static rsp::stop_record next(kd::binding& target) {
    for (unsigned cycles = 0; cycles < 100000; ++cycles)
        if (auto stop = target.advance()) return *stop;
    throw std::runtime_error("no settled stop within the fixture limit");
}
static void resume(kd::binding& target, rsp::token token, rsp::run_kind kind) {
    auto result = target.resume(token, {{1, kind, {}}});
    check(std::holds_alternative<rsp::accepted>(result), "expected admitted resume");
}

class peer final : public sc::sc_module {
public:
    sc::sc_event tick;
    unsigned visits = 0;
    SC_HAS_PROCESS(peer);
    explicit peer(sc::sc_module_name name) : sc_module(name) {
        SC_METHOD(visit);
        sensitive << tick;
        dont_initialize();
    }
private:
    void visit() {
        if (++visits < 3) tick.notify(sc::SC_ZERO_TIME);
    }
};

static void program(kalam::platform::decoded_platform& soc) {
    soc.loader.stage({{0,0x100000b7},{4,0x04100113},{8,0x002080a3},
                      {12,0x0010c183},{16,0x20001237},{20,0xf0322023},{24,0xf0022223}});
    soc.cpu0.run_cycles(18);
}

static void trace_result(kalam::platform::decoded_platform& soc, const std::ostringstream& console) {
    const auto& result = soc.cpu0.result();
    const auto& state = soc.cpu0.state();
    std::cout << result.cycles << ' ' << result.retired << ' ' << result.fetches << ' '
              << result.reads << ' ' << result.writes << ' ' << sc::sc_time_stamp().value()
              << ' ' << state.pc << ' ' << soc.domain.exit_code() << '\n';
    for (auto reg : state.x) std::cout << reg << ' ';
    std::cout << '\n' << console.str() << '\n';
    soc.dmem_view().write_stats(std::cout);
    soc.peripheral_view("soc.cnt0").write_stats(std::cout);
}

int sc_main(int argc, char** argv) try {
    check(argc == 3 || argc == 4, "select a rung and a scenario");
    const std::string rung = argv[1], scenario = argv[2];
    check(rung == "ut" || rung == "lt", "unsupported rung");
    cci::cci_register_broker(new cci_utils::broker("Debug binding proof"));
    std::ostringstream console;
    kalam::platform::decoded_platform soc(
        "soc", rung == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, console);
    if (scenario == "plain-fw" || scenario == "gate-fw") {
        check(argc == 4, "select a firmware binary");
        std::ifstream image(argv[3], std::ios::binary);
        check(bool(image), "open firmware");
        std::vector<kalam::platform::image_word> words;
        for (std::uint32_t address = 0;; address += 4) {
            std::uint8_t bytes[4];
            image.read(reinterpret_cast<char*>(bytes), sizeof bytes);
            if (image.gcount() == 0) break;
            check(image.gcount() == 4 && address < soc.imem_bytes.get_value(), "firmware fits IMEM words");
            std::uint32_t value = 0;
            for (unsigned i = 0; i < 4; ++i) value |= std::uint32_t(bytes[i]) << (i * 8);
            words.push_back({address, value});
        }
        soc.loader.stage(std::move(words));
        soc.cpu0.run_cycles(100000);
        std::optional<kd::binding> target;
        if (scenario == "gate-fw") target.emplace(soc, false);
        const auto start = std::chrono::steady_clock::now();
        if (target) check(next(*target).reason == rsp::stop_kind::exit, "gated firmware EXIT");
        else sc::sc_start();
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start);
        check(soc.cpu0.result().stopped && soc.domain.exit_code() == 0, "firmware EXIT zero");
        std::cout << "HOST_NS " << elapsed.count() << '\n' << "FINAL\n";
        trace_result(soc, console);
        return 0;
    }
    if (scenario == "common" || scenario == "attach" || scenario == "stepped") {
        program(soc);
        std::ostringstream trace;
        soc.cpu0.trace_tx.set_value(true);
        soc.cpu0.set_trace_stream(&trace);
        kd::binding target(soc, scenario != "common");
        unsigned stops = 0;
        for (;;) {
            const auto stop = next(target);
            if (stop.terminal) {
                check(stop.reason == rsp::stop_kind::exit && stop.exit_value == 0, "real EXIT zero");
                break;
            }
            const auto before = soc.cpu0.inspect();
            std::ostringstream stats_before, stats_after;
            soc.dmem_view().write_stats(stats_before);
            soc.peripheral_view("soc.cnt0").write_stats(stats_before);
            auto token = stop.state;
            check(std::holds_alternative<rsp::stop_record>(target.inspect()), "stopped inspect");
            check(std::holds_alternative<std::vector<rsp::reg_value>>(
                target.read_registers(token,1,{1,2,3,32})), "stopped register read");
            check(std::holds_alternative<rsp::bytes>(
                target.read_memory(token,1,0x10000001,1)), "stopped memory read");
            check(std::get<std::string>(target.monitor(token,{"cci","get","soc.quantum_cycles"})) == "1\n",
                  "stopped CCI read");
            const rsp::point inert{rsp::point_kind::hardware_execute,0x100,4};
            token = std::get<rsp::token>(target.change_point(token,1,inert,true));
            token = std::get<rsp::token>(target.change_point(token,1,inert,false));
            std::this_thread::sleep_for(std::chrono::microseconds(5 * ++stops));
            soc.dmem_view().write_stats(stats_after);
            soc.peripheral_view("soc.cnt0").write_stats(stats_after);
            const auto after = soc.cpu0.inspect();
            check(before.ticks == after.ticks && before.retired == after.retired &&
                      before.registers->x == after.registers->x && before.registers->pc == after.registers->pc &&
                      stats_before.str() == stats_after.str(), "stopped inspection preserves state and statistics");
            resume(target,token,scenario == "stepped" ? rsp::run_kind::single_step : rsp::run_kind::continue_run);
        }
        check(stops == (scenario == "common" ? 0u : scenario == "attach" ? 1u : 7u),
              "expected number of debugger stops");
        std::cout << "FINAL\n";
        trace_result(soc, console);
        std::cout << trace.str();
        return 0;
    }
    if (scenario == "exit-wide") {
        soc.loader.stage({{0,0x20001237},{4,0x10000113},{8,0xf0222223}});
        soc.cpu0.run_cycles(18);
        kd::binding target(soc, false);
        const auto end = next(target);
        check(end.terminal && end.reason == rsp::stop_kind::exit && end.exit_value == 256,
              "the binding preserves the real full-width nonzero EXIT");
    } else if (scenario == "halt") {
        soc.loader.stage({{0, 0x00100093}, {4, 0x00100073}});
        soc.domain.schedule(soc.domain.period() * 10, true, true);
        soc.domain.schedule(soc.domain.period() * 14, true, false);
        soc.cpu0.run_cycles(30);
        kd::binding target(soc, false);
        std::uint64_t previous_epoch = 0;
        for (unsigned visit = 0; visit < 2; ++visit) {
            const auto stop = next(target);
            check(stop.reason == rsp::stop_kind::target_halt && !stop.terminal &&
                      stop.state.epoch != previous_epoch, "report both strict halt visits in distinct epochs");
            previous_epoch = stop.state.epoch;
            auto regs = std::get<std::vector<rsp::reg_value>>(target.read_registers(stop.state, 1, {1, 32}));
            check(regs[0].value == rsp::bytes{1,0,0,0} && regs[1].value == rsp::bytes{4,0,0,0},
                  "halt exposes settled x1 and PC");
            check(std::holds_alternative<rsp::error>(
                      target.resume(stop.state, {{1, rsp::run_kind::single_step, {}}})),
                  "single step must not clear architectural halt");
            resume(target, stop.state, rsp::run_kind::continue_run);
        }
        const auto end = next(target);
        check(end.terminal && end.reason == rsp::stop_kind::budget && !end.exit_value &&
                  soc.cpu0.result().cycles == 30, "halt preserves the real budget and no EXIT");
    } else {
        check(scenario == "watch" || scenario == "edit", "unknown scenario");
        peer independent("peer");
        bool notified = false;
        soc.domain.attach([&](auto edge, const auto&) {
            if (edge == 7 && !notified) {
                notified = true;
                independent.tick.notify(sc::SC_ZERO_TIME);
            }
        });
        program(soc);
        kd::binding target(soc, true);
        auto stop = next(target);
        check(stop.reason == rsp::stop_kind::attach, "initial attach stops before execution");
        auto token = stop.state;
        for (auto addr : {0x2000000cu,0x20000f04u}) {
            check(std::get<rsp::error>(target.read_memory(token,1,addr,4)).kind == rsp::error_kind::access,
                  "write-only register has no debug value");
            check(std::get<rsp::error>(
                      target.change_point(token,1,{rsp::point_kind::write,addr,4},true)).kind ==
                      rsp::error_kind::capability, "write-only register refuses value watch");
        }
        token = std::get<rsp::token>(target.change_point(
            token,1,{rsp::point_kind::write,0x10000001,1},true));
        resume(target, token, rsp::run_kind::continue_run);
        stop = next(target);
        check(stop.reason == rsp::stop_kind::write_watch && stop.address == 0x10000001,
              "stop before watched store");
        check(independent.visits == 3, "all same-time peer activity settles before the stop");
        const auto before = sc::sc_time_stamp();
        check(soc.cpu0.result().fetches == 2 && soc.cpu0.result().writes == 0, "preview did not admit fetch or store");
        check(std::get<rsp::bytes>(target.read_memory(stop.state,1,0x10000001,1)) == rsp::bytes{0} &&
                  std::get<std::string>(target.monitor(stop.state,{"cci","get","soc.quantum_cycles"})) == "1\n" &&
                  before == sc::sc_time_stamp(), "stopped observations preserve time and memory");
        std::uint8_t expected = 65;
        if (scenario == "edit") {
            expected = 66;
            const auto invalid = target.write_registers(stop.state,1,{{2,{expected,0,0,0}},{32,{9,0,0,0}}});
            check(std::get<rsp::error>(invalid).kind == rsp::error_kind::range &&
                      std::get<std::vector<rsp::reg_value>>(target.read_registers(stop.state,1,{2}))[0].value ==
                          rsp::bytes{65,0,0,0},
                  "a misaligned PC rejects the whole edit without changing registers");
            auto edited = std::get<rsp::token>(target.write_registers(stop.state,1,{{2,{expected,0,0,0}}}));
            check(std::get<rsp::error>(target.read_registers(stop.state,1,{2})).kind == rsp::error_kind::stale,
                  "register edits invalidate previous tokens");
            token = std::get<rsp::token>(target.change_point(edited,1,{rsp::point_kind::write,0x10000001,1},false));
        } else token = stop.state;
        resume(target, token, rsp::run_kind::single_step);
        stop = next(target);
        check(stop.reason == rsp::stop_kind::step && soc.cpu0.result().fetches == 3 &&
                  soc.cpu0.result().writes == 1 &&
                  std::get<rsp::bytes>(target.read_memory(stop.state,1,0x10000001,1)) == rsp::bytes{expected},
              "retained watch passes one fetch and one store");
        resume(target, stop.state, rsp::run_kind::continue_run);
        stop = next(target);
        check(stop.terminal && stop.reason == rsp::stop_kind::exit && stop.exit_value == 0 &&
                  console.str() == std::string(1, static_cast<char>(expected)),
              "actual firmware EXIT after one console effect");
    }
    std::cout << "BINDING_PASS " << rung << ' ' << scenario << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
