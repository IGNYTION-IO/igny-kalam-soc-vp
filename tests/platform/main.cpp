// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-14
// Description : Platform skeleton test with wrapper fixtures.
// =============================================================================
// Explicit wrapper fixtures only. These are not the Kalam memory, decoder or simctl IP.
#include <kalam/platform/skeleton.hpp>
#include <cci/utils/broker.h>
#include <tlm_utils/simple_target_socket.h>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>

static void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

class hop : public sc_core::sc_module {
public:
    tlm_utils::simple_target_socket<hop> in{"in"};
    tlm_utils::simple_initiator_socket<hop> out{"out"};
    unsigned calls = 0;
    explicit hop(sc_core::sc_module_name n) : sc_module(n) { in.register_b_transport(this, &hop::transport); }
    void transport(tlm::tlm_generic_payload& gp, sc_core::sc_time& t) { ++calls; out->b_transport(gp, t); }
};

class fixture : public sc_core::sc_module {
public:
    tlm_utils::simple_target_socket<fixture> fetch{"fetch"}, data{"data"};
    kalam::platform::execution_domain& domain;
    bool ut;
    std::string test;
    unsigned fetches = 0, reads = 0, writes = 0, effects = 0;
    unsigned sampled_input = 7, observed_input = 0;
    std::uint64_t first_read_kernel = 0, first_read_cycle = 0;
    std::uint32_t word = 0x80ff00a5, last_store = 0;
    std::vector<std::uint32_t> program{0x100000b7, 0x0000a103, 0x0000a003, 0x002081a3,
                                       0x0020d183, 0x0030a223, 0x06300213};
    struct pending { std::uint64_t edge; bool read; std::uint32_t address, value; unsigned size; };
    std::vector<pending> queue;
    SC_HAS_PROCESS(fixture);
    fixture(sc_core::sc_module_name n, kalam::platform::execution_domain& d, bool untimed, std::string which)
        : sc_module(n), domain(d), ut(untimed), test(std::move(which)) {
        fetch.register_b_transport(this, &fixture::instruction);
        data.register_b_transport(this, &fixture::access);
        domain.attach([this](auto edge, const auto& time) {
            check(ut || sc_core::sc_time_stamp() == time, "timed settlement follows kernel wait");
            settle(edge);
        });
        if (test == "input1" || test == "input16" || test == "pause") SC_THREAD(input_change);
        if (test == "unwind") SC_THREAD(kill_cpu);
    }
    void input_change() { wait(test == "pause" ? 1000 : 180, sc_core::SC_NS); sampled_input = 9; }
    void kill_cpu() {
        wait(180, sc_core::SC_NS);
        sc_core::sc_process_handle process(sc_core::sc_find_object("soc.cpu0.run"));
        check(process.valid(), "CPU process exists for kernel unwind");
        process.kill();
        sc_core::sc_stop();
    }
    void instruction(tlm::tlm_generic_payload& gp, sc_core::sc_time&) {
        ++fetches;
        check(gp.is_read() && gp.get_data_length() == 4, "fetch request shape");
        if (test == "fetch_error") { gp.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE); return; }
        const auto index = gp.get_address() / 4;
        check(index < program.size(), "fixture fetch out of range");
        for (unsigned i = 0; i < 4; ++i) gp.get_data_ptr()[i] = program[index] >> (8 * i);
        gp.set_response_status(tlm::TLM_OK_RESPONSE);
    }
    void access(tlm::tlm_generic_payload& gp, sc_core::sc_time& delay) {
        const auto cycle = ut ? domain_cycle() : (sc_core::sc_time_stamp() + delay).value() / domain.period().value();
        check(domain.published(cycle), "retirement/control frame must precede data access");
        check(domain.at(cycle).retire, "legal load/store has retirement intent");
        settle(cycle);
        auto* status = gp.get_extension<kalam::access_status>();
        check(status, "initiator supplies typed status");
        if (test == "typed_error" || test == "undefined") {
            status->result = test == "undefined" ? kalam::access_status::category::undefined : kalam::access_status::category::blocked;
            status->code = "FIXTURE_BLOCKED"; status->question = "fixture-question";
            gp.set_response_status(tlm::TLM_OK_RESPONSE); return;
        }
        if (test == "response_error") { gp.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE); return; }
        if (test == "missing_response") return;
        if (test == "latency") { delay += domain.period(); gp.set_response_status(tlm::TLM_OK_RESPONSE); return; }
        if (test == "wait") { wait(domain.period()); gp.set_response_status(tlm::TLM_OK_RESPONSE); return; }
        const auto size = gp.get_data_length();
        check(size == 1 || size == 2 || size == 4, "data width preserved");
        check(gp.get_streaming_width() == size, "streaming width preserved");
        check(gp.get_byte_enable_length() == size, "byte enables preserve width");
        for (unsigned i = 0; i < size; ++i) check(gp.get_byte_enable_ptr()[i] == TLM_BYTE_ENABLED, "enabled payload lane");
        std::uint32_t value = 0;
        const auto address = static_cast<std::uint32_t>(gp.get_address());
        if (gp.is_read()) {
            if (!reads) { first_read_kernel = sc_core::sc_time_stamp().value(); first_read_cycle = cycle; }
            ++reads;
            if (test == "hole") { word = 0; status->result = kalam::access_status::category::hole; }
            if (test == "input1" || test == "input16") { word = sampled_input; observed_input = sampled_input; }
            for (unsigned i = 0; i < size; ++i) gp.get_data_ptr()[i] = word >> (8 * ((address & 3) + i));
        } else {
            ++writes;
            for (unsigned i = 0; i < size; ++i) value |= std::uint32_t(gp.get_data_ptr()[i]) << (8 * i);
        }
        queue.push_back({cycle + 1, gp.is_read(), address, value, size});
        gp.set_response_status(tlm::TLM_OK_RESPONSE);
    }
    std::uint64_t domain_cycle() const {
        std::uint64_t c = 0;
        while (domain.published(c + 1)) ++c;
        return c;
    }
    void settle(std::uint64_t edge) {
        while (!queue.empty() && queue.front().edge <= edge) {
            const auto p = queue.front(); queue.erase(queue.begin());
            if (p.read) { ++effects; continue; }
            if (p.address == 0x10000004) {
                last_store = p.value;
                domain.request_stop(p.value);
            } else {
                for (unsigned i = 0; i < p.size; ++i) {
                    const unsigned shift = 8 * ((p.address & 3) + i);
                    word = (word & ~(0xffu << shift)) | (((p.value >> (8 * i)) & 0xff) << shift);
                }
            }
        }
    }
};

int sc_main(int argc, char** argv) {
    try {
        check(argc == 2, "one test case required");
        const std::string test = argv[1];
        if (test == "unwind") sc_core::sc_report_handler::set_actions(sc_core::SC_FATAL, sc_core::SC_THROW);
        const bool ut = test == "ut" || test == "raw_defaults_ut";
        cci::cci_register_broker(new cci_utils::broker("Kalam wrapper test broker"));
        auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
        broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(test == "lt16" || test == "reset" || test == "hold" || test == "input16" || test == "raw_defaults_lt" || test == "delayed_controls" ? 16u : test == "zero_quantum" ? 0u : 1u));
        if (test == "clock") broker.set_preset_cci_value("soc.clock_hz", cci::cci_value(12500000u));
        if (test == "rung") broker.set_preset_cci_value("soc.cpu0.abstraction", cci::cci_value(std::string("cx")));
        if (test == "typo") broker.set_preset_cci_value("soc.cpu0.typo", cci::cci_value(true));
        broker.set_preset_cci_value("soc.cpu0.trace_tx", cci::cci_value(true));
        kalam::platform::skeleton soc("soc", ut ? kalam::cpu::rung::ut : kalam::cpu::rung::lt);
        if (test.rfind("raw_defaults_", 0) != 0 && test != "delayed_controls")
            soc.domain.schedule(sc_core::SC_ZERO_TIME, true, false);
        if (test == "delayed_controls") soc.domain.schedule(sc_core::sc_time(100, sc_core::SC_NS), true, false);
        soc.domain.add_commit_barrier(0x10000004, 0x10000008);
        fixture target("target", soc.domain, ut, test);
        std::uint64_t observed_edge = 0, observed_retired = 0;
        std::vector<std::uint64_t> settled_edges;
        soc.domain.attach([&](auto edge, const auto&) {
            settled_edges.push_back(edge);
            while (observed_edge < edge) observed_retired += soc.domain.at(observed_edge++).retire;
        });
        std::ostringstream trace;
        soc.cpu0.set_trace_stream(&trace);
        hop first("first"), second("second");
        soc.cpu0.fetch.bind(target.fetch);
        soc.cpu0.data.bind(first.in); first.out.bind(second.in); second.out.bind(target.data);
        if (test.rfind("misaligned", 0) == 0) target.program = {0x100000b7, 0x00108093,
            test == "misaligned_lh" ? 0x00009103u : test == "misaligned_lhu" ? 0x0000d103u : 0x0000a103u};
        if (test == "reset" || test == "hold") {
            target.program = {0x100000b7, 0x0000a103, 0x0000006f};
            soc.domain.schedule(sc_core::sc_time(200, sc_core::SC_NS), test == "hold", test == "hold");
        }
        if (test == "input1" || test == "input16" || test == "hole") target.program = {0x100000b7, 0x0000a103, 0x00000073};
        if (test == "pause") target.program = {0x100000b7, 0x0000006f};
        if (test == "delayed_controls") target.program = {0x0000006f};
        if (test != "budget") soc.cpu0.run_cycles(test == "ut" || test == "lt1" || test == "lt16" ? 16 : 8);
        sc_core::sc_start();
        check(test != "clock" && test != "zero_quantum" && test != "rung" && test != "typo" && test != "budget", "invalid configuration was accepted");
        const auto& result = soc.cpu0.result();
        if (test == "ut" || test == "lt1" || test == "lt16") {
            check(result.error.empty() && result.done && result.stopped, "successful bounded run stops after closing edge");
            check(result.cycles == 10 && result.retired == 6 && result.eligible == 6, "reset and retirement cycle accounting");
            check(target.fetches == 6 && first.calls == 5 && second.calls == 5, "exactly one transaction per issued request through two hops");
            check(target.reads == 3 && target.effects == 3 && target.writes == 2, "x0 read effect and each effect exactly once");
            check(target.word == 0xa5ff00a5 && target.last_store == 0xa5ff, "subword payloads and fresh pre-edge reads");
            check(soc.cpu0.state().x[4] == 0 && soc.cpu0.state().pc == 24, "no instruction after stop edge");
            check(sc_core::sc_time_stamp() == (ut ? sc_core::SC_ZERO_TIME : sc_core::sc_time(400, sc_core::SC_NS)), "rung time");
            if (!ut) check(target.first_read_kernel == sc_core::sc_time(test == "lt16" ? 160 : 200, sc_core::SC_NS).value(), "quantum controls actual temporal lead");
            check(trace.str().find("width=1 read=0") != std::string::npos, "trace uses consumed CCI preset and actual payload width");
            check(observed_edge == 10 && observed_retired == 6, "all participants finish stop edge after stop callback");
            soc.domain.settle(10);
            check(target.effects == 3 && target.writes == 2 && observed_retired == 6, "repeated settlement has no duplicate effects");
        } else if (test.rfind("raw_defaults_", 0) == 0 || test == "delayed_controls") {
            const bool delayed = test == "delayed_controls";
            check(result.error.empty() && result.done && !result.stopped && result.cycles == 8,
                  "default controls complete the bounded run without EXIT");
            for (std::uint64_t cycle = 2; cycle < 8; ++cycle) {
                const auto ctrl = soc.domain.at(cycle);
                const bool reset_released = delayed && cycle >= 4;
                const bool released = delayed && cycle >= 6;
                check(ctrl.rst_n == reset_released && ctrl.boot_hold == !released && ctrl.retire == released,
                      "raw defaults and delayed first event pass through two synchronizer flops");
            }
            check(result.retired == (delayed ? 2u : 0u) && result.eligible == (delayed ? 2u : 0u),
                  "no eligible instruction while default raw reset remains asserted");
            check(target.fetches == (delayed ? 2u : 0u) && first.calls == 0 && second.calls == 0 &&
                  target.reads == 0 && target.writes == 0 && target.effects == 0,
                  "default reset and hold produce no fetch or data transaction");
            check(soc.cpu0.state().pc == 0 && !soc.cpu0.state().halted, "default-control CPU state");
            check(sc_core::sc_time_stamp() == (ut ? sc_core::SC_ZERO_TIME : sc_core::sc_time(320, sc_core::SC_NS)),
                  "default-control budget uses the selected rung time");
            check(observed_edge == 8 && observed_retired == result.retired, "default-control final edge settled");
        } else if (test.rfind("misaligned", 0) == 0) {
            check(result.error.empty() && result.retired == 2 && result.eligible == 4, "halted clocks remain eligible");
            check(soc.cpu0.state().cause == kalam::cpu::halt_reason::misaligned_load, "misaligned load halts");
            check(first.calls == 0 && target.effects == 0 && target.fetches == 3, "halting load and halted clocks issue no data request");
        } else if (test == "reset" || test == "hold") {
            check(result.error.empty() && soc.cpu0.state().pc == 0 && soc.cpu0.state().x[1] == 0, "synchronized reset clears CPU");
            check(target.fetches == 3 && target.reads == 1 && target.effects == 1, "first asserted reset cycle suppresses fetch and data");
            check(test == "reset" ? !soc.domain.at(7).rst_n : soc.domain.at(7).boot_hold, "exact-edge raw control takes two samples");
            check(soc.domain.at(6).rst_n && !soc.domain.at(6).boot_hold, "old controls remain immutable");
            check(std::find(settled_edges.begin(), settled_edges.end(), 7) != settled_edges.end(), "synchronized control assertion bounds quantum");
        } else if (test == "input1" || test == "input16" || test == "hole") {
            check(result.error.empty() && result.retired == 2 && target.effects == 1, "one successful read before halt");
            check(soc.cpu0.state().x[2] == (test == "hole" ? 0u : test == "input1" ? 9u : 7u), "input interleaving or MAP hole value");
            check(soc.cpu0.state().cause == kalam::cpu::halt_reason::ecall, "fixture ECALL halts architecturally");
        } else if (test == "pause") {
            check(result.done && result.error.empty() && !result.stopped && result.cycles == 8, "budget exhaustion pauses successfully");
            check(sc_core::sc_time_stamp() == sc_core::sc_time(320, sc_core::SC_NS) && target.sampled_input == 7, "pending autonomous event cannot run beyond budget boundary");
        } else if (test == "unwind") {
            check(!result.done && result.error.empty() && result.cycles == 5, "kernel unwind must propagate without being converted into a run error");
        } else {
            check(!result.error.empty() && !soc.cpu0.state().halted, "transport failure stays a run failure, never an ISA halt");
            check(result.retired == (test == "fetch_error" ? 0u : 1u), "failed instruction never commits");
            check(target.effects == 0 && target.queue.empty(), "failed transaction has no effects");
            if (test == "typed_error") check(result.error.find("fixture-question") != std::string::npos, "typed question preserved");
        }
        if (test == "ut" || test == "lt1" || test == "lt16") {
            for (const auto cycle : {2u, 3u})
                check(soc.domain.at(cycle) == kalam::ip::ctrl_state{true, true, false},
                      "RST-04 holds the core through both post-reset sampling clocks");
            check(soc.domain.at(4) == kalam::ip::ctrl_state{true, false, true},
                  "first fetch follows the two post-reset boot-hold samples at UT and LT");
        }
        // Literal edge vectors include a short reset pulse while raw hold is low,
        // then an ordinary hold assertion/release. No CPU or kernel scheduling
        // is used to derive these expected states.
        kalam::platform::execution_domain pulse(25000000, 1);
        pulse.schedule(sc_core::SC_ZERO_TIME, true, false);
        pulse.schedule(pulse.period() * 4, false, false);
        pulse.schedule(pulse.period() * 6, true, false);
        pulse.schedule(pulse.period() * 10, true, true);
        pulse.schedule(pulse.period() * 12, true, false);
        const bool resets[] = {false,false,true,true,true,true,false,false,true,true,true,true,true,true,true};
        const bool holds[] = {true,true,true,true,false,false,false,true,true,true,false,false,true,true,false};
        for (unsigned c = 0; c < 15; ++c) {
            const auto ctrl = pulse.controls(c);
            check(ctrl.reset_n == resets[c] && ctrl.boot_hold == holds[c],
                  "RST-04 reset pulse and ordinary hold keep their clocked two-stage priorities");
        }
        for (const auto cycle : {0u, 1u}) {
            const auto initial = soc.domain.at(cycle);
            check(!initial.rst_n && initial.boot_hold && !initial.retire,
                  "RST-04: boot-hold synchronizer resets high while chip reset is low");
        }
        check(soc.cpu0.abstraction.is_locked() && soc.cpu0.trace_tx.is_locked() && soc.quantum_cycles.is_locked(), "configuration frozen at elaboration");
        const auto old = soc.domain.at(0);
        bool refused = false;
        try { soc.domain.publish(0, true); } catch (const std::logic_error&) { refused = true; }
        check(refused && soc.domain.at(0) == old, "duplicate publication refused without history mutation");
        refused = false;
        try { soc.domain.schedule(sc_core::sc_time(1, sc_core::SC_US), true, false); } catch (const std::logic_error&) { refused = true; }
        check(refused, "live controls explicitly refused");
        check(broker.get_unconsumed_preset_values().empty(), "CCI presets consumed");
        std::cout << "WRAPPER_PASS " << test << " cycles=" << result.cycles << " retired=" << result.retired << '\n';
        return 0;
    } catch (const std::exception& e) {
        const std::string test = argc == 2 ? argv[1] : "";
        const std::string error = e.what();
        const std::string expected = test == "clock" ? "clock_hz" : test == "zero_quantum" ? "quantum_cycles" :
            test == "rung" ? "abstraction" : test == "typo" ? "unconsumed platform preset" : test == "budget" ? "budget" : "";
        if (!expected.empty() && error.find(expected) != std::string::npos) {
            std::cout << "WRAPPER_REFUSED " << test << ' ' << error << '\n'; return 0;
        }
        std::cerr << "WRAPPER_ASSERT: " << e.what() << '\n'; return 1;
    }
}
