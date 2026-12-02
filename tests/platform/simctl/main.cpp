// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-27
// Description : Platform test: full graph with simulation control.
// =============================================================================
// Real CPU, memories, decoder, GPIO, counters and simulation control.
#include <kalam/platform/decoded_platform.hpp>
#include <cci/utils/broker.h>
#include <iostream>
#include <sstream>

namespace P = kalam::platform;
namespace D = kalam::regs::generated;
static void check(bool value, const char* why) { if (!value) throw std::runtime_error(why); }
static std::uint32_t imm(unsigned rd, unsigned rs, int value, unsigned funct = 0, unsigned opcode = 0x13) {
    return (std::uint32_t(value) & 0xfff) << 20 | rs << 15 | funct << 12 | rd << 7 | opcode;
}
static void address(std::vector<std::uint32_t>& words, unsigned reg, std::uint32_t value) {
    const auto high = std::uint32_t((std::uint64_t(value) + 0x800) & 0xfffff000);
    words.push_back(high | reg << 7 | 0x37); words.push_back(imm(reg, reg, int(value - high)));
}
static std::uint32_t store(unsigned src, unsigned base, unsigned off = 0) {
    return (off >> 5) << 25 | src << 20 | base << 15 | 2u << 12 | (off & 31) << 7 | 0x23;
}
static std::uint32_t load(unsigned rd, unsigned base, unsigned off = 0) { return imm(rd, base, int(off), 2, 3); }
static const kalam::ip::counters::core& counter(kalam::ip::view_base& view) {
    if (auto* ut = dynamic_cast<kalam::ip::counters::ut*>(&view)) return ut->functional_core();
    return dynamic_cast<kalam::ip::counters::lt&>(view).functional_core();
}
struct timing_probe : sc_core::sc_module {
    P::execution_domain domain{25000000, 1};
    std::ostringstream stream;
    P::console_output console{"console", stream};
    P::exit_control exit{"exit", domain};
    SC_HAS_PROCESS(timing_probe);
    explicit timing_probe(sc_core::sc_module_name name) : sc_module(name) { SC_THREAD(run); }
    void run() {
        const auto tick = domain.period();
        console.put_char('A', tick * 2); console.put_char('A', tick * 2);
        console.put_char(0, tick * 3);
        exit.exit_request(0x800001abu, tick * 4); exit.exit_request(7, tick * 4);
        check(stream.str().empty() && !domain.stop_requested(), "annotated host effects never happen early");
        wait(tick); check(stream.str().empty() && !domain.stop_requested(), "host events retain future timestamps");
        wait(tick); wait(sc_core::SC_ZERO_TIME);
        check(stream.str() == "AA" && console.events().size() == 2 && !domain.stop_requested(), "equal characters remain separate timed events");
        wait(tick); wait(sc_core::SC_ZERO_TIME);
        check(stream.str() == std::string("AA\0", 3) && console.events().back().at == tick * 3, "binary console byte is preserved");
        wait(tick); wait(sc_core::SC_ZERO_TIME);
        check(domain.stop_requested() && domain.exit_code() == 0x800001abu && exit.events().size() == 2,
              "first actual EXIT preserves all code bits");
        check(exit.events().front().at == tick * 4, "stop happens at annotated time");
        sc_core::sc_pause();
    }
};

// An external-initiator contract probe, separate from the CPU program. A CPU
// suppresses LSU stores during reset, so it cannot issue this admitted/cancelled write.
struct cancel_probe : sc_core::sc_module {
    P::execution_domain domain{25000000, 1};
    kalam::ip::sticky_fault_sink faults;
    P::ip_bindings bindings{domain, faults};
    std::ostringstream stream;
    P::console_output console{"console", stream};
    P::exit_control exit{"exit", domain};
    kalam::ip::simctl::lt sim{"simctl0", D::soc_simctl0, P::generated_identity(), domain, faults, domain.period()};
    kalam::ip::counters::lt cnt{"cnt0", D::soc_cnt0, P::generated_identity(), domain, faults, domain.period()};
    tlm_utils::simple_initiator_socket<cancel_probe> bus{"bus"}, counter_bus{"counter_bus"};
    SC_HAS_PROCESS(cancel_probe);
    explicit cancel_probe(sc_core::sc_module_name name) : sc_module(name) {
        bus.bind(sim.socket); counter_bus.bind(cnt.socket);
        sim.console.bind(console); sim.exit_out.bind(exit);
        bindings.add(sim); bindings.add(cnt);
        domain.attach([this](auto, const auto&) { console.settle(); exit.settle(); });
        domain.schedule(sc_core::SC_ZERO_TIME, true, false);
        domain.schedule(domain.period() * 2, false, false);
        domain.schedule(domain.period() * 6, true, false);
        SC_THREAD(run);
    }
    void run() {
        for (unsigned cycle = 0; cycle < 12; ++cycle) {
            domain.publish(cycle, false);
            if (cycle == 4) {
                unsigned char bytes[4]{7, 0, 0, 0}; kalam::access_status status;
                tlm::tlm_generic_payload gp; gp.set_extension(&status);
                gp.set_command(tlm::TLM_WRITE_COMMAND); gp.set_address(4); gp.set_data_ptr(bytes);
                gp.set_data_length(4); gp.set_streaming_width(4); gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
                auto delay = sc_core::SC_ZERO_TIME; bus->b_transport(gp, delay); gp.clear_extension<kalam::access_status>();
                check(gp.is_response_ok() && status.result == kalam::access_status::category::ok, "first-reset-cycle EXIT is admitted by the actual target");
            }
            wait(domain.period()); domain.settle(cycle + 1);
            check(!domain.stop_requested() && exit.events().empty(), "reset-cancelled EXIT never reaches production stop handler");
        }
        check(sim.eng().stats().reset_cancels == 1 && stream.str().empty() && faults.empty(), "actual simctl reset cancellation is measured once");
        check(cnt.functional_core().instret().value == 0 && cnt.functional_core().cycle().value == 2,
              "counter reset and post-reset clocks share the cancellation frame");
        sc_core::sc_pause();
    }
};

int sc_main(int argc, char** argv) {
    try {
        check(argc == 2, "one simulation-control case required");
        const std::string test = argv[1];
        cci::cci_register_broker(new cci_utils::broker("Kalam simulation-control integration"));
        kalam::adapters::require_admitted_runtime();
        if (test == "host_timing") { timing_probe probe("host"); sc_core::sc_start(); }
        else if (test == "host_final_drain") {
            std::ostringstream stream;
            P::decoded_platform soc("soc", kalam::cpu::rung::lt, stream);
            soc.loader.stage({{0, 0x0000006f}});
            const auto closing = soc.domain.period() * 5;
            soc.console.put_char('Z', closing);
            soc.exit.exit_request(0x800001abu, closing);
            soc.cpu0.run_cycles(5);
            // Stop at the boundary before its timed wakeups run. The production
            // root's final settlement must drain both host queues at this edge.
            sc_core::sc_start(closing, sc_core::SC_RUN_TO_TIME);
            check(sc_core::sc_time_stamp() == closing && stream.str().empty() &&
                  !soc.domain.stop_requested(), "closing-edge events remain pending before final drain");
            soc.domain.settle(5);
            check(stream.str() == "Z" && soc.console.events().size() == 1 &&
                  soc.exit.events().size() == 1 && soc.domain.exit_code() == 0x800001abu &&
                  soc.domain.stop_requested(), "production final settlement drains console and EXIT without a wakeup");
            soc.domain.settle(5);
            check(stream.str() == "Z" && soc.exit.events().size() == 1,
                  "repeated final drain preserves exactly-once host delivery");
        }
        else if (test == "lt_cancel") { cancel_probe probe("soc"); sc_core::sc_start(); }
        else {
            const bool ut = test.rfind("ut", 0) == 0, hold = test.find("hold") != std::string::npos;
            const bool reset = test.find("reset") != std::string::npos, halt = test.find("halt") != std::string::npos;
            const bool budget = test.find("budget") != std::string::npos, fail = test.find("fail") != std::string::npos;
            const bool alias = test.find("alias") != std::string::npos;
            const bool secondary = test.find("secondary") != std::string::npos;
            const std::uint32_t code = fail ? 0x800001abu : 0;
            auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
            broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(test.find("16") != std::string::npos ? 16u : 1u));
            std::ostringstream console;
            P::decoded_platform soc("soc", ut ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, console);
            const kalam::regs::bank_desc* simctl = &D::soc_simctl0;
            if (secondary) {
                for (auto* bank : D::peripheral_banks)
                    if (std::string(bank->ip) == "simctl" && std::string(bank->instance) != "soc.simctl0") simctl = bank;
                check(simctl != &D::soc_simctl0, "secondary test uses an added generated simctl instance");
            }
            std::vector<std::uint32_t> words;
            address(words, 1, 0x10000000); words.push_back(imm(2, 0, 0x5a)); words.push_back(store(2, 1));
            address(words, 3, D::soc_gpio0.base); words.push_back(store(2, 3));
            address(words, 4, simctl->base | (alias ? 0x0abc0000u : 0));
            words.push_back(imm(5, 0, 0x141));
            const unsigned first_putc = words.size(); words.push_back(store(5, 4)); words.push_back(store(5, 4));
            words.push_back(load(6, 4)); words.push_back(store(5, 4, 8)); words.push_back(load(7, 4, 8));
            address(words, 8, D::soc_cnt0.base);
            const auto cycle_read = words.size(); words.push_back(load(9, 8));
            const auto instret_read = words.size(); words.push_back(load(10, 8, 8));
            address(words, 11, code);
            const auto exit_index = words.size(); words.push_back(halt ? 0x00000073u : budget ? 0x0000006fu : store(11, 4, 4));
            words.push_back(imm(13, 0, 1)); words.push_back(store(13, 1)); words.push_back(store(13, 4));
            words.push_back(store(13, 4, 4)); words.push_back(0x00000073);
            std::vector<P::image_word> image;
            for (unsigned i = 0; i < words.size(); ++i) image.push_back({4 * i, words[i]});
            soc.loader.stage(std::move(image));
            if (hold) {
                soc.domain.schedule(soc.domain.period() * 8, true, true);
                soc.domain.schedule(soc.domain.period() * 12, true, false);
            }
            if (reset) {
                soc.domain.schedule(soc.domain.period() * 10, false, false);
                soc.domain.schedule(soc.domain.period() * 14, true, false);
            }
            const unsigned limit = reset ? 20 : 80;
            soc.cpu0.run_cycles(limit); sc_core::sc_start();
            const auto& result = soc.cpu0.result(); const auto& cnt = counter(soc.peripheral_view("soc.cnt0"));
            bool late_refused = false;
            try { soc.domain.add_commit_barrier([](const auto&) { return true; }); }
            catch (const std::invalid_argument&) { late_refused = true; }
            check(late_refused, "commit policy cannot change after execution");
            if (!result.error.empty()) std::cout << "SIMCTL_DIAGNOSTIC " << result.error << '\n';
            check(result.done && result.error.empty() && soc.faults.empty() && soc.loader.completed(), "real simulation-control graph completes without model errors");
            if (reset || halt || budget) {
                check(!result.stopped && !soc.domain.stop_requested() && soc.exit.events().empty() && result.cycles == limit,
                      "reset, halt and budget exhaustion are not a successful EXIT");
                if (reset) {
                    check(console.str().empty() && soc.imem_core().word(0) == 0 && soc.dmem_core().word(0) == 0,
                          "reset before EXIT erases the real program and suppresses host effects");
                    check(result.retired == 7 && cnt.instret().value == 0 && cnt.cycle().value == (ut ? 0u : 2u), "shared reset reaches actual counters");
                } else {
                    check(console.str() == "AA" && result.retired == (halt ? exit_index : limit - 5u), "bounded execution retains actual PUTC and retirement");
                    check(soc.cpu0.state().halted == halt, "ISA halt and running timeout stay distinct");
                    check(cnt.instret().value == result.retired && cnt.cycle().value == (ut ? result.retired : limit - 5u), "halted LT clocks remain eligible");
                }
            } else {
                const unsigned retired = exit_index + 1, start = hold ? 14 : 5;
                check(result.stopped && soc.domain.stop_requested() && soc.domain.exit_code() == code,
                      "committed real EXIT stops with its full-width code");
                check(result.cycles == start + retired && result.retired == retired + (hold ? 5u : 0u), "EXIT retires once at its closing edge");
                check(!soc.cpu0.state().halted && soc.cpu0.state().x[13] == 0 && soc.dmem_core().word(0) == 0x5a,
                      "no instruction or side effect after EXIT, including with a long quantum");
                check(cnt.instret().value == retired && cnt.cycle().value == retired, "both real counters include the EXIT edge before stop");
                check(soc.cpu0.state().x[6] == 0 && soc.cpu0.state().x[7] == 0 &&
                      soc.cpu0.state().x[9] == cycle_read && soc.cpu0.state().x[10] == instret_read, "write-only, hole and pre-edge counter reads route normally");
                check(console.str() == "AA" && soc.console.events().size() == 2 && soc.exit.events().size() == 1, "PUTC repetition and one EXIT reach production hosts");
                for (unsigned i = 0; i < 2; ++i)
                    check(soc.console.events()[i].at == (ut ? sc_core::SC_ZERO_TIME : soc.domain.period() * double(start + first_putc + i + 1)), "PUTC is printed at its store edge");
                check(soc.exit.events().front().value == code && soc.exit.events().front().at == sc_core::sc_time_stamp(), "EXIT handler records the real stop edge");
                check(sc_core::sc_time_stamp() == (ut ? sc_core::SC_ZERO_TIME : soc.domain.period() * double(result.cycles)), "kernel stops on the EXIT closing edge");
            }
        }
        std::cout << "PLATFORM_SIMCTL_PASS " << test << '\n'; return 0;
    } catch (const std::exception& error) { std::cerr << "PLATFORM_SIMCTL_ASSERT: " << error.what() << '\n'; return 1; }
}
