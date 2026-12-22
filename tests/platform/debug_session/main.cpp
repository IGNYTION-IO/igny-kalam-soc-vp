// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-12-02
// Description : Owner-driven debug session tests with the real platform.
// =============================================================================
#include <kalam/platform/debug_session.hpp>
#include <kalam/platform/decoded_platform.hpp>
#include <cci/utils/broker.h>
#include <fstream>
#include <functional>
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
    std::function<void()> on_stop;
    void stopped(const R::stop_record& record) override {
        records.push_back(record);
        if (on_stop) on_stop();
        if (refuse_terminal && record.terminal) throw std::runtime_error("stop callback failed");
    }
};

template<class F>
void refused(F&& f) {
    try { f(); } catch (const std::invalid_argument&) { return; } catch (const std::logic_error&) { return; }
    throw std::runtime_error("session should have refused operation");
}

void plain_firmware(kalam::cpu::rung rung, const std::string& demo, const char* filename) {
    check(demo == "blink" || demo == "counters", "unknown firmware demo");
    std::ifstream image(filename, std::ios::binary);
    check(bool(image), "open firmware image");
    std::vector<P::image_word> words;
    for (std::uint32_t address = 0;; address += 4) {
        unsigned char bytes[4];
        image.read(reinterpret_cast<char*>(bytes), sizeof bytes);
        if (image.gcount() == 0 && image.eof() && !image.bad()) break;
        check(image.gcount() == 4, "read a complete firmware word");
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4; ++i) value |= std::uint32_t(bytes[i]) << (8 * i);
        words.push_back({address, value});
    }
    auto broker = cci::cci_get_global_broker(cci::cci_originator("plain run"));
    broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(1u));
    broker.set_preset_cci_value("soc.cpu0.abstraction", cci::cci_value(rung == kalam::cpu::rung::ut ? "ut" : "lt"));
    constexpr std::uint64_t budget = 100000;
    std::ostringstream output;
    stops sink;
    auto session = P::debug_session::make({rung, budget, false, {}}, output);
    session->stage_imem(std::move(words));
    for (std::uint64_t i = 0; i <= budget; ++i) {
        session->advance(sink);
        const auto result = session->report();
        if (result.phase == session_phase::running) {
            check(!result.stop && !result.cpu, "running firmware has no parked state");
            continue;
        }
        if (result.phase != session_phase::finished || result.completion != session_completion::exited)
            throw std::runtime_error("plain firmware did not reach EXIT: " + result.detail);
        check(!result.endpoint && result.stop && result.stop->exit_value == 0 && result.cpu &&
              result.cpu->retired > 0 && result.cpu->cycles == result.cpu->retired + 5 &&
              result.cpu->cycles < budget && sink.records.size() == 1,
              "plain firmware must publish only zero EXIT and the whole-run counts");
        const auto console = output.str();
        if (demo == "blink") {
            check(console.empty() && result.cpu->retired > 8000, "blink delay must finish without PUTC");
        } else {
            const auto hex = [](const std::string& value) {
                return value.find_first_not_of("0123456789abcdef") == std::string::npos;
            };
            check(console.size() == 38 && console.substr(0, 2) == "C=" &&
                  console.substr(18, 3) == "\nI=" && console.back() == '\n' &&
                  hex(console.substr(2, 16)) && hex(console.substr(21, 16)),
                  "counters must emit both complete PUTC lines");
        }
        std::cout << console << "PLAIN_RUN_PASS " << demo << " cycles=" << result.cpu->cycles
                  << " instret=" << result.cpu->retired << '\n';
        return;
    }
    throw std::runtime_error("plain firmware exceeded the driver bound");
}

struct test_adder final : kalam::cpu::alu_adder_rtl {
    bool wrong = false;
    unsigned calls = 0;
    std::uint32_t sum(std::uint32_t a, std::uint32_t b, bool sub) override {
        ++calls;
        const auto model = sub ? a - b : a + b;
        return wrong && a == 0 && b == 65 && !sub ? model ^ 1u : model;
    }
};

struct test_comparator final : kalam::cpu::br_cmp_rtl {
    bool wrong = false;
    unsigned calls = 0;
    bool taken(std::uint32_t a, std::uint32_t b, std::uint32_t op) override {
        ++calls;
        check(op <= 1, "fixture unexpectedly executed another branch operation");
        return op == 0 ? a == b : wrong || a != b;
    }
};

void blocks(kalam::cpu::rung rung, const std::string& mode) {
    test_adder adder;
    test_comparator comparator;
    adder.wrong = mode == "rtl_adder" || mode == "shadow_adder";
    comparator.wrong = mode == "rtl_comparator" || mode == "shadow_comparator";
    const bool missing = mode == "missing";
    const bool bad_shadow = mode == "shadow_adder" || mode == "shadow_comparator";
    const std::string selection = missing ? "rtl" : mode.substr(0, mode.find('_'));
    check(selection == "model" || selection == "rtl" || selection == "shadow", "invalid block test");
    auto broker = cci::cci_get_global_broker(cci::cci_originator("block test"));
    broker.set_preset_cci_value("soc.cpu0.core.alu_adder.view", cci::cci_value(selection));
    broker.set_preset_cci_value("soc.cpu0.core.br_cmp.view", cci::cci_value(selection));
    std::ostringstream output;
    stops sink;
    auto session = P::debug_session::make({rung, 20, bad_shadow, {}}, output);
    if (mode == "model") {
        for (const char* name : {"soc.cpu0.core.alu_adder.view", "soc.cpu0.core.br_cmp.view"}) {
            const auto metadata = broker.get_param_handle(name).get_metadata();
            for (const char* key : {"class", "spec_ref", "rungs", "rtl", "soc_effect", "allowed"})
                check(metadata.has_entry(key), (std::string(name) + " metadata missing " + key).c_str());
            const auto allowed = metadata.at("allowed").get_list();
            check(allowed.size() > 0 && allowed[0].to_json() == "\"model,rtl,shadow\"",
                  (std::string(name) + " must describe all three block views").c_str());
        }
    }
    session->bind_blocks(missing ? nullptr : &adder, &comparator);
    // LUI simctl base, ADDI 'A', unequal branch to PUTC, ADDI +1,
    // PUTC and EXIT. A reversed branch skips the second ADDI.
    session->stage_imem({{0, 0x200011b7}, {4, 0x04100093}, {8, 0x00109463},
                         {12, 0x00108093}, {16, 0xf011a023}, {20, 0xf001a223}});
    auto drive = [&] {
        for (unsigned i = 0; i != 21; ++i) {
            session->advance(sink);
            auto result = session->report();
            if (result.phase != session_phase::running) return result;
        }
        throw std::runtime_error("block test exceeded driver bound");
    };
    if (bad_shadow) {
        const auto paused = drive();
        check(paused.phase == session_phase::parked && paused.stop &&
              paused.stop->reason == R::stop_kind::attach && paused.detail.empty(),
              "attach must park before any mismatch is reported");
        check(adder.calls == 0 && comparator.calls == 0, "boot must not evaluate blocks");
        const auto resumed = session->target().resume(paused.stop->state, {{1, R::run_kind::continue_run, {}}});
        check(std::holds_alternative<R::accepted>(resumed), "resume block test");
    }
    const auto result = drive();
    check(result.phase == session_phase::finished, "block test must terminate");
    if (missing) {
        check(result.completion == session_completion::failed && !result.stop && !result.cpu &&
              result.detail.find("CPU block view requires RTL") != std::string::npos,
              "unbuilt RTL must be a configuration refusal");
    } else if (bad_shadow) {
        const std::string expected = adder.wrong
            ? "SHADOW_MISMATCH alu_adder.sum_o rtl=0x40 model=0x41 at cycle 6, pc=0x00000004"
            : "SHADOW_MISMATCH br_cmp.taken_o rtl=0x1 model=0x0 at cycle 7, pc=0x00000008";
        check(result.completion == session_completion::failed && result.detail == expected &&
              result.cpu && result.cpu->retired == (adder.wrong ? 1u : 2u) &&
              output.str().empty() && sink.records.size() == 2,
              "shadow must report only the first mismatch and leave its instruction unretired");
    } else {
        const auto expected = adder.wrong || comparator.wrong ? "A" : "B";
        check(result.completion == session_completion::exited && result.stop &&
              result.stop->exit_value == 0 && output.str() == expected,
              "program must use the selected block outputs");
        const unsigned expected_calls = selection == "model" ? 0u : comparator.wrong ? 5u : 6u;
        check(adder.calls == expected_calls && comparator.calls == expected_calls,
              "blocks must see only executed instructions and match the selected view");
    }
    std::cout << "BLOCKS_PASS " << mode << '\n';
}

void halt_report(kalam::cpu::rung rung, const std::string& source) {
    using kalam::cpu::halt_reason;
    struct halt_case {
        const char* name;
        std::uint32_t instruction;
        halt_reason cause;
    };
    const halt_case cases[] = {
        {"ecall", 0x00000073, halt_reason::ecall},
        {"ebreak", 0x00100073, halt_reason::ebreak},
        {"illegal", 0xffffffff, halt_reason::illegal},
        {"misaligned_load", 0x00202083, halt_reason::misaligned_load},
        {"misaligned_store", 0x00002123, halt_reason::misaligned_store},
        {"misaligned_target", 0x0020006f, halt_reason::misaligned_target},
    };
    const bool attach = source == "attach";
    const bool endpoint = source == "endpoint";
    const bool target = source == "target";
    const bool budget_edge = source == "budget_edge";
    const bool debugging = attach || endpoint || target;
    const halt_case* selected = nullptr;
    for (const auto& c : cases)
        if (source == c.name || ((debugging || budget_edge) && c.cause == halt_reason::ebreak)) selected = &c;
    check(selected, "unknown halt case");

    P::debug_session_plan plan{rung, budget_edge ? 7u : 12u, attach, {}};
    if (endpoint) plan.endpoint = P::debug_endpoint{"127.0.0.1", 12345};
    std::ostringstream output;
    stops sink;
    auto session = P::debug_session::make(plan, output);
    session->stage_imem({{0, 0x00000013}, {4, selected->instruction}});
    const auto drive = [&] {
        for (unsigned i = 0; i < 13; ++i) {
            session->advance(sink);
            const auto report = session->report();
            if (report.phase != session_phase::running) return report;
        }
        throw std::runtime_error("halt test exceeded driver bound");
    };
    const auto resume = [&](R::target& debugger, const P::debug_session_report& report) {
        check(report.stop.has_value(), "expected a resumable stop");
        const auto resumed = debugger.resume(report.stop->state, {{1, R::run_kind::continue_run, {}}});
        check(std::holds_alternative<R::accepted>(resumed), "debugger must be able to resume");
    };
    if (attach) {
        const auto parked = drive();
        check(parked.stop && parked.stop->reason == R::stop_kind::attach, "expected attach stop");
        resume(session->target(), parked);
    }
    if (target) {
        session->advance(sink);
        check(session->report().phase == session_phase::running, "acquire debugger after first advance");
        (void)session->target();
    }
    const auto result = drive();
    check(result.stop && result.stop->reason == R::stop_kind::target_halt &&
          !result.stop->exit_value && result.stop->target_code == selected->name &&
          result.cpu && result.cpu->registers && result.cpu->registers->pc == 4 &&
          result.cpu->cause == selected->cause && result.cpu->retired == 1,
          "halt must report the settled faulting instruction");

    if (debugging) {
        check(result.phase == session_phase::parked && !result.stop->terminal &&
              !result.cpu->terminal && !result.halt &&
              result.completion == session_completion::pending, "debugger halt must park");
        resume(session->target(), result);
        const auto done = drive();
        check(done.completion == session_completion::budget, "debugger can resume a halted epoch");
    } else {
        check(result.phase == session_phase::finished && result.stop->terminal &&
              result.cpu->terminal && result.completion == session_completion::halted,
              "plain CPU halt must finish with a terminal stop");
        check(result.halt && result.halt->cause == selected->cause && result.halt->pc == 4 &&
              result.halt->instret == 1 && result.halt->cycle == 7 && result.cpu->cycles == 7 &&
              result.detail.empty(), "typed halt fields must describe the faulting instruction at edge 7");
        check(sink.records.size() == 1 && sink.records.front().terminal &&
              sink.records.front().reason == R::stop_kind::target_halt,
              "publish exactly one terminal halt");
        refused([&] { session->advance(sink); });
    }
}

void missing_datapath(kalam::cpu::rung rung, std::string block) {
    auto broker = cci::cci_get_global_broker(cci::cci_originator("datapath test"));
    const auto parameter = "soc.cpu0.core." + block + ".view";
    broker.set_preset_cci_value(parameter, cci::cci_value(std::string("rtl")));
    std::ostringstream output;
    stops sink;
    auto session = P::debug_session::make({rung, 12, false, {}}, output);
    session->stage_imem({{0, 0x00100073}});
    session->advance(sink);
    const auto result = session->report();
    check(result.completion == session_completion::failed && !result.cpu && !result.stop &&
          result.detail == "CPU block view requires RTL: " + parameter,
          "missing datapath RTL must be refused explicitly at elaboration");
}

struct datapath_alu final : kalam::cpu::alu_rtl {
    unsigned calls = 0;
    unsigned fault_op = 10;
    std::uint32_t fault_rhs = 0;
    std::uint32_t res(std::uint32_t a, std::uint32_t b, std::uint32_t op) override {
        ++calls;
        std::uint32_t result;
        switch (op) {
        case 0: result = a + b; break;
        case 1: result = a - b; break;
        case 2: result = a << (b & 31); break;
        case 3: result = (a ^ 0x80000000u) < (b ^ 0x80000000u); break;
        case 8: result = a | b; break;
        default: throw std::runtime_error("unexpected ALU operation in fixture");
        }
        return a == 65 && b == fault_rhs && op == fault_op ? result ^ 1u : result;
    }
};

struct datapath_immediates final : kalam::cpu::imm_gen_rtl {
    struct word { std::uint32_t instruction, type, immediate; };
    std::vector<word> fixture;
    std::uint32_t fault_instruction = 0, fault_bit = 0;
    unsigned calls = 0;
    std::uint32_t imm(std::uint32_t instruction, std::uint32_t type) override {
        ++calls;
        for (const auto& word : fixture) {
            if (word.instruction != instruction) continue;
            check(word.type == type, "wrong immediate selector");
            return word.immediate ^ (instruction == fault_instruction ? fault_bit : 0);
        }
        throw std::runtime_error("immediate generator called on an unexpected instruction");
    }
};

void datapath(kalam::cpu::rung rung, const std::string& mode) {
    using word = datapath_immediates::word;
    struct fixture_case {
        const char* name;
        word operation;
        unsigned alu_op;
        std::uint32_t expected, faulty, bit;
    };
    const fixture_case cases[] = {
        {"add",   {0x00408193, 0, 4},      0, 69, 68, 1},
        {"sub",   {0x402081b3, 0, 0x402},  1, 63, 62, 1},
        {"shift", {0x002091b3, 0, 2},      2, 260, 261, 1},
        {"logic", {0x0020e1b3, 0, 2},      8, 67, 66, 1},
        {"slt",   {0x0020a1b3, 0, 2},      3, 0, 1, 1},
        {"i",     {0x00408193, 0, 4},      0, 69, 70, 1},
        {"s",     {0x0012a223, 1, 4},      0, 65, 0, 4},
        {"b",     {0x00000463, 2, 8},      0, 20, 24, 4},
        {"u",     {0x000011b7, 3, 4096},   0, 4096, 4097, 1},
        {"j",     {0x008001ef, 4, 8},      0, 20, 24, 4},
    };
    const auto first = mode.find('_');
    const auto second = mode.find('_', first + 1);
    const bool matrix = second == std::string::npos;
    const auto selection = mode.substr(0, first);
    const auto block = mode.substr(first + 1, second - first - 1);
    const bool correct_immediate = !matrix && mode.substr(second + 1) == "correct";
    const bool fault = !matrix && !correct_immediate;
    const auto probe = fault ? mode.substr(second + 1) : std::string("add");
    const fixture_case* selected = nullptr;
    for (const auto& c : cases)
        if (probe == c.name) selected = &c;
    check(selected, "unknown datapath fixture");

    test_adder adder;
    datapath_alu alu;
    datapath_immediates immediate;
    const word setup[] = {{0x04100093, 0, 65}, {0x00200113, 0, 2}, {0x100002b7, 3, 0x10000000}};
    const word load{0x0042a203, 0, 4};
    const word halt{0x00100073, 0, 1};
    immediate.fixture = {setup[0], setup[1], setup[2], selected->operation, load, halt};
    if (fault && block == "alu") {
        alu.fault_op = selected->alu_op;
        alu.fault_rhs = probe == "add" ? 4 : 2;
    }
    if (fault && block == "imm") {
        immediate.fault_instruction = selected->operation.instruction;
        immediate.fault_bit = selected->bit;
    }
    const auto alu_view = matrix || block == "alu" ? selection : std::string("model");
    const auto imm_view = !matrix && block == "imm" ? selection : std::string("model");
    auto broker = cci::cci_get_global_broker(cci::cci_originator("datapath test"));
    broker.set_preset_cci_value("soc.cpu0.core.alu.view", cci::cci_value(alu_view));
    broker.set_preset_cci_value("soc.cpu0.core.imm_gen.view", cci::cci_value(imm_view));
    broker.set_preset_cci_value("soc.cpu0.core.alu_adder.view",
                                cci::cci_value(matrix ? block : std::string("model")));
    std::ostringstream output;
    stops sink;
    auto session = P::debug_session::make({rung, 20, false, {}}, output);
    session->bind_blocks(&adder, nullptr, &alu, &immediate);
    session->stage_imem({{0,setup[0].instruction}, {4,setup[1].instruction}, {8,setup[2].instruction},
                         {12,selected->operation.instruction}, {16,load.instruction},
                         {20,halt.instruction}, {24,halt.instruction}});
    for (unsigned i = 0; i < 21; ++i) {
        session->advance(sink);
        if (session->report().phase == session_phase::finished) break;
    }
    const auto result = session->report();
    check(result.cpu && result.cpu->registers && result.phase == session_phase::finished,
          "datapath program needs a terminal snapshot");
    if (fault && selection == "shadow") {
        const std::string port = block == "alu" ? "alu.res_o" : "imm_gen.imm_o";
        check(result.completion == session_completion::failed && result.cpu->retired == 3 &&
              result.detail.find("SHADOW_MISMATCH " + port) == 0 &&
              result.detail.find("at cycle 8, pc=0x0000000c") != std::string::npos,
              "shadow must identify the fault before retirement");
        return;
    }
    check(result.completion == session_completion::halted, "datapath program must reach EBREAK");
    const auto& regs = *result.cpu->registers;
    const auto value = probe == "s" ? regs.x[4] : probe == "b" || probe == "j" ? regs.pc : regs.x[3];
    check(value == (fault ? selected->faulty : selected->expected),
          "selected RTL value must drive the architectural consumer");
    if (correct_immediate)
        check(immediate.calls == (imm_view == "model" ? 0u : 6u),
              "immediate generator must see every executed instruction");
    if (matrix) {
        check(alu.calls == (alu_view == "model" ? 0u : 6u), "ALU must see every executed instruction");
        const bool uses_adder = alu_view != "rtl" && block != "model";
        check(adder.calls == (uses_adder ? 6u : 0u), "ALU and adder composition must match the selected views");
    }
}

struct test_pc_unit final : kalam::cpu::pc_unit_rtl {
    state current{0xdeadbeef, true};
    unsigned edges = 0, decisions = 0;
    std::string fault;
    std::vector<inputs> observed;
    std::optional<inputs> prepared_pins;
    std::function<void(bool)> check_hold;
    std::function<void(unsigned)> on_edge;
    decision decide(const inputs& pins) override {
        ++decisions;
        observed.push_back(pins);
        prepared_pins = pins;
        if (pins.ctrl == 0x2400000 && pins.imm == 1 && current.pc == 0)
            check(pins.alu_res == 1, "unused ALU result must reach the PC block");
        const bool redirect = (pins.ctrl & 12) || ((pins.ctrl & 128) && pins.br_taken);
        std::uint32_t target = current.pc + 4;
        if (pins.ctrl & 4) target = pins.alu_res & ~1u;
        else if (redirect) target = current.pc + pins.imm;
        return {current.pc + ((fault == "pc4" || fault == "link") ? 8u : 4u),
                (fault == "misaligned" || fault == "pc4") || (fault != "no_misaligned" && redirect && bool(target & 3))};
    }
    state now() const override { return current; }
    state edge(bool held, bool halt, const inputs& pins) override {
        if (check_hold) check_hold(held);
        if (held || !prepared_pins) {
            check(!halt && pins.ctrl == 0 && !pins.br_taken && pins.imm == 0 && pins.alu_res == 0,
                  "held and idle PC pins must be zero, including halt");
        } else {
            const auto& expected = *prepared_pins;
            check(pins.ctrl == expected.ctrl && pins.br_taken == expected.br_taken &&
                  pins.imm == expected.imm && pins.alu_res == expected.alu_res,
                  "each PC edge must receive the complete decision pins");
        }
        prepared_pins.reset();
        ++edges;
        if (on_edge) on_edge(edges);
        if (held) {
            if (fault != "reset" && fault != "both" && !(fault == "hold" && edges > 7)) current.pc = 0;
            if (fault != "halt_reset" && fault != "both" && !(fault == "rearm" && edges > 7)) current.halted = false;
        } else if (!current.halted) {
            if (halt) {
                if (fault != "halted") current.halted = true;
                if (fault == "halt_pc") current.pc += 4;
            } else {
                if (pins.ctrl & 4) current.pc = fault == "jalr_bit" ? pins.alu_res : pins.alu_res & ~1u;
                else if ((pins.ctrl & 8) || ((pins.ctrl & 128) && pins.br_taken && fault != "branch"))
                    current.pc += pins.imm;
                else current.pc += 4;
                if (fault == "closing" || (fault == "budget" && edges == 6) ||
                    (fault == "exit" && (pins.ctrl & (1u << 11)))) current.pc += 4;
                if (fault == "raw_pc") current.pc = 0x10000005;
                if (fault == "unconditional_branch" && pins.br_taken) current.pc += pins.imm;
            }
        }
        return current;
    }
};

void pc_authority(kalam::cpu::rung rung, const std::string& which) {
    auto broker = cci::cci_get_global_broker(cci::cci_originator("PC authority"));
    const bool order = which == "order";
    broker.set_preset_cci_value("soc.cpu0.core.pc_unit.view", cci::cci_value(std::string(order ? "shadow" : "rtl")));
    test_pc_unit pc;
    if (which == "pc4") pc.fault = "link";
    if (which == "misaligned" || which == "halted" || which == "halt_pc") pc.fault = which;
    if (which == "auipc") pc.fault = "raw_pc";
    if (order) pc.fault = "both";
    std::ostringstream output;
    auto session = P::debug_session::make({rung, 12, false, {}}, output);
    session->bind_blocks(nullptr, nullptr, nullptr, nullptr, &pc);
    auto* soc = dynamic_cast<kalam::platform::decoded_platform*>(sc_core::sc_find_object("soc"));
    check(soc != nullptr, "PC authority composition");
    if (which == "target") {
        for (unsigned i = 0; i < 3; ++i) refused([&] { (void)session->target(); });
    }
    if (which == "pc4") session->stage_imem({{0, 0x004000ef}, {4, 0x00100073}});
    else if (which == "auipc") session->stage_imem({{0, 0x00100093}, {4, 0x00000117}});
    else session->stage_imem({{0, 0x00100093}, {4, 0x00100073}});
    stops sink;
    for (unsigned i = 0; i < 16 && session->report().phase != session_phase::finished; ++i)
        session->advance(sink);
    const auto result = session->report();
    check(result.phase == session_phase::finished && result.cpu, "PC authority settles");
    check(broker.get_param_handle("soc.cpu0.core.pc_unit.view").is_locked(), "PC view must be locked");
    if (order) {
        check(result.detail.find("SHADOW_MISMATCH pc_unit.pc_o") == 0,
              "closing PC mismatch must precede halted mismatch");
    } else if (which == "auipc") {
        check(result.completion == session_completion::budget && result.cpu->registers &&
              result.cpu->registers->x[2] == 0x10000005, "AUIPC must consume the RTL PC");
    } else {
        check(result.completion == session_completion::halted && result.halt && result.stop && result.stop->terminal,
              "RTL authority must end with terminal architectural halt");
        const auto expected_cause = which == "misaligned" ? kalam::cpu::halt_reason::misaligned_target :
                                                                  kalam::cpu::halt_reason::ebreak;
        check(result.halt->cause == expected_cause && result.halt->pc == (which == "misaligned" ? 0u : 4u),
              "RTL misalignment and instruction halt PC must be authoritative");
        if (which == "pc4")
            check(result.cpu->registers->x[1] == 8, "JAL link must consume the RTL PC+4");
        if (which == "halt_pc")
            check(result.cpu->registers->pc == 8, "halt snapshot must retain settled RTL PC");
    }
    std::cout << "PC_AUTHORITY_PASS " << which << '\n';
}

void pc_session(kalam::cpu::rung rung, const std::string& mode, const std::string& fault) {
    auto broker = cci::cci_get_global_broker(cci::cci_originator("pc session"));
    broker.set_preset_cci_value("soc.cpu0.core.pc_unit.view", cci::cci_value(mode));
    test_adder adder;
    test_comparator comparator;
    datapath_alu alu;
    datapath_immediates immediates;
    immediates.fixture = {{0x00100093, 0, 1}, {0x00100073, 0, 1}};
    if (fault == "none") {
        for (const auto* block : {"alu_adder", "br_cmp", "alu", "imm_gen"})
            broker.set_preset_cci_value(std::string("soc.cpu0.core.") + block + ".view", cci::cci_value(mode));
    }
    test_pc_unit pc;
    pc.fault = fault == "stop" ? "closing" : fault;
    std::ostringstream output;
    auto session = P::debug_session::make({rung, fault == "budget" ? 6u : 8u, false, {}}, output);
    session->bind_blocks(&adder, &comparator, &alu, &immediates, fault == "missing" ? nullptr : &pc);
    if (fault == "stop") {
        auto* soc = dynamic_cast<kalam::platform::decoded_platform*>(sc_core::sc_find_object("soc"));
        check(soc != nullptr, "session composition must exist");
        pc.on_edge = [soc](unsigned edges) { if (edges == 6) soc->domain.request_stop(0); };
    }
    const bool terminal = fault == "exit" || fault == "fail" || fault == "budget";
    if (terminal) {
        session->stage_imem({{0, 0x200010b7}, {4, fault == "fail" ? 0xf010a223u : 0xf000a223u}});
        pc.fault = fault == "budget" ? "budget" : "exit";
    } else if (fault == "access") session->stage_imem({{0, 0x200002b7}, {4, 0x3002a303}});
    else if (fault == "branch") session->stage_imem({{0, 0x00000463}});
    else if (fault == "jalr_bit") session->stage_imem({{0, 0x00900067}});
    else if (fault == "no_misaligned") session->stage_imem({{0, 0x0020006f}});
    else session->stage_imem({{0, 0x00100093}, {4, 0x00100073}});
    stops sink;
    P::debug_session_report result;
    for (unsigned i = 0; i < 12; ++i) {
        session->advance(sink);
        result = session->report();
        if (result.phase == session_phase::finished) break;
    }
    if (fault == "missing") {
        check(result.phase == session_phase::finished && result.completion == session_completion::failed &&
              result.detail.find("CPU block view requires RTL") != std::string::npos && pc.edges == 0,
              "missing PC backend must fail at elaboration");
        return;
    }
    check(result.phase == session_phase::finished && result.cpu, "pc session must settle");
    if (fault == "access") {
        check(result.completion == session_completion::failed &&
              result.detail.find("IP_NOT_IMPLEMENTED") != std::string::npos &&
              pc.edges == 6 && result.cpu->cycles == 6 && result.cpu->retired == 1,
              "refused data transport must preserve ERROR and commit no PC edge");
        return;
    }
    if (mode == "model" || fault == "none" || fault == "raw_pc") {
        check(result.completion == session_completion::halted && result.halt &&
              result.halt->pc == (fault == "raw_pc" ? 0x10000005u : 4u) && result.cpu->retired == 1, "pc session normal halt");
        check(pc.edges == (mode == "model" ? 0u : 7u), "one edge per committed cycle");
    } else {
        const bool held = fault == "reset" || fault == "halt_reset";
        const bool opening = fault == "pc4" || fault == "misaligned" || fault == "no_misaligned";
        const bool halting = fault == "halted" || fault == "halt_pc";
        const unsigned cycle = held ? 0 : halting || fault == "exit" || fault == "fail" ? 6 : 5;
        const std::string port = fault == "halted" || fault == "halt_reset" ? "halted_o" :
                                 fault == "pc4" ? "pc4_o" :
                                 (fault == "misaligned" || fault == "no_misaligned") ? "misaligned_o" : "pc_o";
        check(result.completion == session_completion::failed &&
              result.detail.find("SHADOW_MISMATCH pc_unit." + port) == 0 &&
              result.detail.find("at cycle " + std::to_string(cycle)) != std::string::npos,
              ("wrong pc shadow report: " + result.detail).c_str());
        check(result.detail.find(", pc=0x0000000" + std::string(cycle == 6 ? "4" : "0")) != std::string::npos,
              "shadow report must carry the instruction PC");
        check(pc.edges == cycle + (opening ? 0 : 1) &&
              result.cpu->cycles == pc.edges, "closing edge must count, opening must not");
        check(result.cpu->retired == (held || opening ? 0u : fault == "exit" || fault == "fail" ? 2u : 1u), "retirement at mismatch edge");
        if (opening) {
            auto* soc = dynamic_cast<kalam::platform::decoded_platform*>(sc_core::sc_find_object("soc"));
            check(soc != nullptr && soc->cpu0.result().fetches == 1 &&
                  soc->cpu0.result().reads == 0 && soc->cpu0.result().writes == 0,
                  "opening mismatch preserves one real fetch and no data access");
        }
    }
    std::cout << "PC_SESSION_PASS " << mode << " " << fault << '\n';
}

void pc_loop(kalam::cpu::rung rung, const std::string& scenario) {
    auto broker = cci::cci_get_global_broker(cci::cci_originator("pc loop"));
    broker.set_preset_cci_value("soc.cpu0.core.pc_unit.view",
                                cci::cci_value(std::string(scenario == "raw_pc" ? "rtl" : "shadow")));
    broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(16u));
    std::ostringstream output;
    kalam::platform::decoded_platform soc("soc", rung, output);
    test_pc_unit pc;
    soc.cpu0.bind_blocks(nullptr, nullptr, nullptr, nullptr, &pc);
    const bool terminal = scenario == "exit" || scenario == "fail" || scenario == "halt";
    if (scenario == "exit" || scenario == "fail") {
        soc.loader.stage({{0, 0x200010b7}, {4, scenario == "fail" ? 0xf010a223u : 0xf000a223u}});
        pc.fault = "exit";
    } else {
        soc.loader.stage({{0, 0x00100093}, {4, 0x00100073}});
        if (scenario == "halt") pc.fault = "halt_pc";
    }
    soc.cpu0.run_cycles(scenario == "budget" ? 6 : 24);
    pc.check_hold = [&](bool held) {
        const auto ctrl = soc.domain.controls(pc.edges);
        check(held == (!ctrl.reset_n || ctrl.boot_hold), "each edge must carry reset or hold");
    };
    if (scenario == "reset_alone") {
        soc.domain.schedule(soc.domain.period() * 9, false, false);
        soc.domain.schedule(soc.domain.period() * 12, true, false);
    }
    if (scenario == "raw_pc") pc.fault = "raw_pc";
    const bool held_fault = scenario == "hold" || scenario == "rearm";
    if (held_fault) pc.fault = scenario;
    if (scenario == "reset" || held_fault) {
        soc.domain.schedule(soc.domain.period() * 9, true, true);
        soc.domain.schedule(soc.domain.period() * 10, false, true);
        soc.domain.schedule(soc.domain.period() * 12, true, false);
    } else if (scenario == "closing" || scenario == "stop" || scenario == "budget") pc.fault = "closing";
    if (scenario == "stop")
        soc.domain.observe_publication([&](auto cycle, const auto&) {
            if (cycle == 5) soc.domain.request_stop(0);
        });
    sc_core::sc_start();
    const auto& result = soc.cpu0.result();
    check(result.done && pc.edges == result.cycles, "loop must clock each committed cycle once");
    if (scenario == "raw_pc") {
        check(result.error.empty() && soc.cpu0.state().pc == 0x10000005 &&
              result.fetches == 2 && result.retired == 1 && soc.cpu0.state().halted,
              "ungated raw PC fetch must align, wrap and retain raw snapshot PC");
    } else if (held_fault) {
        const std::string port = scenario == "hold" ? "pc_o" : "halted_o";
        check(result.error.find("SHADOW_MISMATCH pc_unit." + port) == 0 &&
              result.error.find("at cycle 11, pc=0x00000004") != std::string::npos &&
              result.cycles == 12 && result.retired == 1,
              ("held rearm mismatch: " + result.error).c_str());
    } else if (terminal || scenario == "budget" || scenario == "closing" || scenario == "stop") {
        check(result.cycles == (terminal ? 7u : 6u) &&
              result.retired == (scenario == "exit" || scenario == "fail" ? 2u : 1u) &&
              result.error.find("SHADOW_MISMATCH pc_unit.pc_o") == 0,
              "LT closing mismatch must settle before next quantum cycle");
        if (rung == kalam::cpu::rung::lt)
            check(sc_core::sc_time_stamp() == soc.domain.period() * result.cycles,
                  "closing mismatch must settle at its own edge");
    } else {
        check(result.error.empty() && result.cycles == 24 &&
              result.retired == 1u,
              "idle cycles and reset while boot hold is already high");
        if (scenario == "reset")
            check(soc.cpu0.state().cause == kalam::cpu::halt_reason::illegal &&
                  soc.cpu0.state().pc == 0, "chip reset clears IMEM before execution resumes");
    }
    std::cout << "PC_LOOP_PASS " << scenario << '\n';
}

void pc_decode(kalam::cpu::rung rung, std::uint32_t instruction, std::uint32_t expected) {
    auto broker = cci::cci_get_global_broker(cci::cci_originator("pc decode"));
    broker.set_preset_cci_value("soc.cpu0.core.pc_unit.view", cci::cci_value("rtl"));
    test_pc_unit pc;
    std::ostringstream output;
    auto session = P::debug_session::make({rung, 6, false, {}}, output);
    session->bind_blocks(nullptr, nullptr, nullptr, nullptr, &pc);
    session->stage_imem({{0, instruction}});
    stops sink;
    for (unsigned i = 0; i < 9 && session->report().phase != session_phase::finished; ++i)
        session->advance(sink);
    check(!pc.observed.empty(), "decoder test must execute");
    check(pc.observed.front().ctrl == expected, "packed ctrl differs from independent expected word");
    std::cout << "PC_DECODE_PASS " << instruction << '\n';
}

void pc_gate(kalam::cpu::rung rung) {
    auto broker = cci::cci_get_global_broker(cci::cci_originator("pc gate"));
    broker.set_preset_cci_value("soc.cpu0.core.pc_unit.view", cci::cci_value("shadow"));
    std::ostringstream output;
    kalam::platform::decoded_platform soc("soc", rung, output);
    test_pc_unit pc;
    soc.cpu0.bind_blocks(nullptr, nullptr, nullptr, nullptr, &pc);
    soc.loader.stage({{0, 0x00100093}, {4, 0x00100073}});
    soc.cpu0.run_cycles(12);
    soc.cpu0.enable_debug_gate([&](std::uint32_t address) -> std::optional<std::uint32_t> {
        return soc.imem_core().word(address / 4);
    }, true);
    const auto drain = [] {
        for (unsigned i = 0; sc_core::sc_pending_activity_at_current_time(); ++i) {
            check(i < 64, "bounded gate drain");
            sc_core::sc_start(sc_core::SC_ZERO_TIME);
        }
    };
    for (unsigned i = 0; i < 10; ++i) {
        sc_core::sc_start();
        drain();
        soc.domain.settle(soc.cpu0.result().cycles);
        drain();
        if (auto stop = soc.cpu0.prepare_gate()) {
            check(stop->reason == kalam::cpu::debug::stop_reason::attach && pc.edges == 5,
                  "attach parks after held edges");
            const auto token = soc.cpu0.invalidate_preview(stop->state);
            check(pc.edges == 5, "discarded preview cannot clock PC");
            soc.cpu0.resume(token, kalam::cpu::debug::run_mode::single_step);
            check(!soc.cpu0.release_gate(), "resume admits a single edge");
            sc_core::sc_start();
            drain();
            soc.domain.settle(soc.cpu0.result().cycles);
            drain();
            check(soc.cpu0.prepare_gate().has_value() && pc.edges == 6 &&
                  soc.cpu0.result().retired == 1, "one committed edge after resume");
            check(soc.cpu0.prepare_gate().has_value() && pc.edges == 6,
                  "parked polling cannot clock PC");
            std::cout << "PC_GATE_PASS\n";
            return;
        }
        check(!soc.cpu0.release_gate(), "held cycles release");
    }
    throw std::runtime_error("gate never reached attach");
}

void pc_late_attachment(kalam::cpu::rung rung, const std::string& entry) {
    auto broker = cci::cci_get_global_broker(cci::cci_originator("late attachment"));
    std::ostringstream output;
    auto session = P::debug_session::make({rung, 12, entry == "attach", {}}, output);
    if (entry == "target") (void)session->target();
    broker.get_param_handle("soc.cpu0.core.pc_unit.view").set_cci_value(cci::cci_value("shadow"));
    test_pc_unit pc;
    session->bind_blocks(nullptr, nullptr, nullptr, nullptr, &pc);
    session->stage_imem({{0, 0x00100073}});
    stops sink;
    session->advance(sink);
    const auto result = session->report();
    check(result.phase == session_phase::finished && result.completion == session_completion::failed &&
          result.detail.find("pc_unit.view=shadow") != std::string::npos && pc.edges == 0,
          "late non-model PC must be refused before execution");
}

void pc_attachment(kalam::cpu::rung rung, const std::string& mode, const std::string& entry) {
    auto broker = cci::cci_get_global_broker(cci::cci_originator("pc attachment"));
    broker.set_preset_cci_value("soc.cpu0.core.pc_unit.view", cci::cci_value(mode));
    std::ostringstream output;
    P::debug_session_plan plan{rung, 12, entry == "attach", {}};
    if (entry == "endpoint") plan.endpoint = P::debug_endpoint{"127.0.0.1", 1234};
    try {
        auto session = P::debug_session::make(plan, output);
        if (entry == "target") (void)session->target();
    } catch (const std::exception& e) {
        check(std::string(e.what()).find("pc_unit.view=" + mode) != std::string::npos,
              "attachment refusal must name the selected view");
        return;
    }
    throw std::runtime_error("attachment must refuse the non-model pc_unit view");
}

int sc_main(int argc, char** argv) try {
    check(argc >= 2 && argc <= 5, "provide a test case or a rung and workload");
    const std::string test = argv[1];
    cci::cci_register_broker(new cci_utils::broker("platform session test"));
    if (argc == 4 && test == "pc_authority") {
        const auto rung = std::string(argv[2]) == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt;
        if (std::string(argv[3]) == "pins") pc_loop(rung, "idle");
        else if (std::string(argv[3]) == "reset") pc_loop(rung, "reset_alone");
        else pc_authority(rung, argv[3]);
        return 0;
    }
    if (argc == 4 && test == "pc_late") {
        pc_late_attachment(std::string(argv[2]) == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, argv[3]);
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "pc_decode") {
        pc_decode(kalam::cpu::rung::ut, std::stoul(argv[3], nullptr, 0), std::stoul(argv[4], nullptr, 0));
        return 0;
    }
    if (argc == 3 && test == "pc_gate") {
        pc_gate(std::string(argv[2]) == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt);
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "pc_loop") {
        pc_loop(std::string(argv[2]) == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, argv[3]);
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "pc_session") {
        pc_session(std::string(argv[2]) == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt,
                   argv[3], argv[4]);
        return 0;
    }
    if (argc == 5 && std::string(argv[1]) == "pc_attachment") {
        pc_attachment(std::string(argv[2]) == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt,
                      argv[3], argv[4]);
        return 0;
    }
    if (argc == 4 && test == "datapath") {
        const std::string rung = argv[2];
        check(rung == "ut" || rung == "lt", "invalid datapath test rung");
        const auto timing = rung == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt;
        const std::string mode = argv[3];
        if (mode == "alu" || mode == "imm_gen") missing_datapath(timing, mode);
        else datapath(timing, mode);
        return 0;
    }
    if (argc == 4 && test == "halt") {
        const std::string rung = argv[2];
        check(rung == "ut" || rung == "lt", "invalid halt test rung");
        halt_report(rung == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, argv[3]);
        return 0;
    }
    if (argc == 3) {
        check(test == "ut" || test == "lt", "invalid block test rung");
        blocks(test == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, argv[2]);
        return 0;
    }
    if (argc == 4) {
        check(test == "ut" || test == "lt", "invalid firmware rung");
        plain_firmware(test == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, argv[2], argv[3]);
        return 0;
    }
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
    for (const auto& endpoint : {P::debug_endpoint{"", 12345}, P::debug_endpoint{"127.0.0.1", 0}})
        refused([&] { P::debug_session::make({kalam::cpu::rung::ut, 10, true, endpoint}, output); });
    const bool renew = test == "ut" || test == "lt";
    const bool exit = renew || test == "sink_failure";
    const bool attach = test != "budget";
    auto session = P::debug_session::make(
        {test == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, 10, attach,
         P::debug_endpoint{"127.0.0.1", 12345}}, output);
    refused([&] { P::debug_session::make({kalam::cpu::rung::lt, 8, true, {}}, output); });
    check(session->report().phase == session_phase::configured &&
          session->report().endpoint->port == 12345 && !session->report().stop,
          "configured session reports supplied endpoint without a fake stop");
    if (renew) refused([&] { session->renew_stop_token(); });
    refused([&] { session->advance(sink); });
    refused([&] { session->stage_imem({}); });
    refused([&] { session->stage_imem({{2, 0}}); });
    // LUI simctl page, LUI x2 high EXIT value, ADDI low bits, SW EXIT.
    if (exit) session->stage_imem({{0, 0x200010b7}, {4, 0x80000137},
                                  {8, 0x1ab10113}, {12, 0xf020a223}});
    else if (test == "budget")
        session->stage_imem({{0, 0x200010b7}, {4, 0x04100113}, {8, 0xf020a023}, {12, 0x0000006f}});
    else session->stage_imem({{0, 0x200002b7}, {4, 0x3002a303}});
    refused([&] { session->stage_imem({{0, 0x13}}); });
    check(session->report().phase == session_phase::staged, "staging has its own phase");
    if (renew) refused([&] { session->renew_stop_token(); });
    auto drive = [&] {
        for (unsigned i = 0; i != 32; ++i) {
            session->advance(sink);
            const auto report = session->report();
            if (report.phase != session_phase::running) return report;
            check(!report.stop && !report.cpu, "running report must clear the previous stop");
        }
        throw std::runtime_error("no stop within the cycle budget");
    };
    if (attach) {
        if (test == "ut" || test == "lt") {
            bool owner_checks_pass = false;
            std::thread other([&] {
                try {
                    refused([&] { session->report(); });
                    refused([&] { session->advance(sink); });
                    owner_checks_pass = true;
                } catch (const std::exception&) {
                }
            });
            other.join();
            check(owner_checks_pass, "foreign-thread operations were not refused");
            sink.on_stop = [&] { refused([&] { session->advance(sink); }); };
        }
        auto paused = drive();
        check(paused.phase == session_phase::parked && paused.stop &&
              paused.stop->reason == R::stop_kind::attach && paused.cpu->cycles == 5 &&
              sink.records.size() == 1, "attach publishes once after boot at the settled gate");
        const auto before = sc_core::sc_time_stamp();
        session->advance(sink);
        check(sink.records.size() == 1 && sc_core::sc_time_stamp() == before,
              "parked polling cannot duplicate a stop or advance time");
        auto resume_token = paused.stop->state;
        if (renew) {
            bool foreign_refused = false;
            std::thread other([&] {
                try { session->renew_stop_token(); }
                catch (const std::logic_error&) { foreign_refused = true; }
            });
            other.join();
            check(foreign_refused, "a foreign thread must be refused even while parked");

            session->renew_stop_token();
            const auto refreshed = session->report();
            auto& target = session->target();
            const auto actual = target.inspect();
            const auto* stop = std::get_if<R::stop_record>(&actual);
            check(refreshed.phase == session_phase::parked && refreshed.stop && refreshed.cpu &&
                  stop && stop->state.epoch == refreshed.stop->state.epoch &&
                  stop->state.sequence == refreshed.stop->state.sequence &&
                  stop->state.revision == refreshed.stop->state.revision &&
                  refreshed.stop->state.epoch == resume_token.epoch &&
                  refreshed.stop->state.sequence == resume_token.sequence &&
                  refreshed.stop->state.revision == resume_token.revision + 1 &&
                  refreshed.cpu->state.revision == refreshed.stop->state.revision &&
                  refreshed.cpu->registers->pc == paused.cpu->registers->pc &&
                  refreshed.cpu->registers->x == paused.cpu->registers->x &&
                  refreshed.cpu->cycles == paused.cpu->cycles &&
                  refreshed.cpu->retired == paused.cpu->retired &&
                  refreshed.stop->reason == paused.stop->reason,
                  "renewal must refresh both stop reports without changing the settled state");
            check(sink.records.size() == 1 && sc_core::sc_time_stamp() == before && output.str().empty(),
                  "renewal must leave time, output and stop publication unchanged");
            const auto stale = target.resume(resume_token, {{1, R::run_kind::continue_run, {}}});
            const auto* error = std::get_if<R::error>(&stale);
            check(error && error->kind == R::error_kind::stale,
                  "the untouched previous client's token must be stale");
            resume_token = refreshed.stop->state;
            session->advance(sink);
            check(sink.records.size() == 1, "polling the refreshed stop must not republish it");
        }
        const auto resumed = session->target().resume(resume_token, {{1, R::run_kind::continue_run, {}}});
        check(std::holds_alternative<R::accepted>(resumed), "target did not accept resume");
        if (renew) {
            refused([&] { session->renew_stop_token(); });
            session->advance(sink);
            check(session->report().phase == session_phase::running, "expected a running session");
            refused([&] { session->renew_stop_token(); });
        }
    }
    if (test == "kernel_failure") {
        sc_core::sc_stop();
        session->advance(sink);
        const auto done = session->report();
        check(done.phase == session_phase::finished && done.completion == session_completion::failed &&
              !done.stop && !done.cpu && !done.detail.empty() && sink.records.size() == 1,
              "kernel failure must clear the old stop, report a diagnostic and emit no new stop");
        refused([&] { session->advance(sink); });
        std::cout << "DEBUG_SESSION_PASS " << test << '\n';
        return 0;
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
              done.cpu->cycles == 10 && done.cpu->retired == 5 && output.str() == "A",
              "budget is preserved with committed PUTC and no EXIT code");
    } else {
        check(done.completion == session_completion::failed && !done.stop->exit_value &&
              done.cpu->cycles == 6 && done.cpu->registers->pc == 4 &&
              done.detail.find("IP_NOT_IMPLEMENTED") != std::string::npos,
              "failed access has a diagnostic and the last settled registers");
    }
    if (renew) refused([&] { session->renew_stop_token(); });
    refused([&] { session->advance(sink); });
    std::cout << "DEBUG_SESSION_PASS " << test << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "DEBUG_SESSION_ASSERT " << e.what() << '\n';
    return 1;
}
