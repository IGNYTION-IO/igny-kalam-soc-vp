// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-26
// Description : Platform test: CPU, IMEM, DMEM and backdoor boot.
// =============================================================================
// Real CPU/IMEM/DMEM and production boot loading. A one-window forwarding fixture
// supplies only the test's data connection; no decoder, simctl or ELF is substituted.
#include <kalam/platform/memory_platform.hpp>
#include <cci/utils/broker.h>
#include <tlm_utils/simple_target_socket.h>
#include <iostream>
#include <sstream>

static void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
namespace P = kalam::platform;
namespace D = kalam::regs::generated;

class data_forwarder : public sc_core::sc_module {
public:
    tlm_utils::simple_target_socket<data_forwarder> in{"in"};
    tlm_utils::simple_initiator_socket<data_forwarder> out{"out"};
    unsigned calls = 0;
    explicit data_forwarder(sc_core::sc_module_name name) : sc_module(name) {
        in.register_b_transport(this, &data_forwarder::access);
    }
    void access(tlm::tlm_generic_payload& gp, sc_core::sc_time& delay) {
        ++calls;
        const auto address = gp.get_address();
        check(address >= 0x10000000 && address < 0x10000000 + D::dmem_bytes,
              "fixture forwards only this explicit DMEM window");
        gp.set_address(address - 0x10000000);
        try { out->b_transport(gp, delay); }
        catch (...) { gp.set_address(address); throw; }
        gp.set_address(address);
    }
};

std::vector<P::image_word> image() {
    const std::uint32_t words[]{0x100000b7, 0x80ff0137, 0x0a510113, 0x0020a023,
        0x00008183, 0x0000c203, 0x00209283, 0x0020d303, 0x003083a3, 0x0040a383, 0x00000073};
    std::vector<P::image_word> result;
    for (unsigned i = 0; i < std::size(words); ++i) result.push_back({i * 4, words[i]});
    return result;
}

// Faulted transport and wrong-window probes use a real IMEM. The driver advances
// real edges; the selected completion is deliberately short, failed or delayed.
class failed_load : public sc_core::sc_module {
public:
    P::execution_domain domain{25000000, 16};
    kalam::ip::sticky_fault_sink faults;
    kalam::ip::memory::imem::lt imem;
    P::ip_bindings bindings;
    tlm_utils::simple_initiator_socket<failed_load> port{"port"};
    std::string mode;
    P::backdoor_loader loader;
    bool wrong_window, refused = false;
    unsigned attempts = 0;
    SC_HAS_PROCESS(failed_load);
    failed_load(sc_core::sc_module_name name, std::string which)
        : sc_module(name), imem("imem", P::generated_identity(), domain, faults, domain.period(), D::imem_bytes),
          bindings(domain, faults), mode(std::move(which)),
          loader(domain, kalam::cpu::rung::lt, D::imem_bytes, [this](auto& gp) {
              ++attempts;
              if (mode == "short" && attempts == 2) return 0u;
              const auto count = port->transport_dbg(gp);
              if (mode == "typed") {
                  gp.template get_extension<kalam::access_status>()->result = kalam::access_status::category::blocked;
                  gp.template get_extension<kalam::access_status>()->code = "INJECTED";
              }
              if (mode == "status") gp.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
              if (mode == "timed") wait(domain.period());
              return count;
          }, [this] { bindings.check(); }), wrong_window(mode == "wrong_window") {
        bindings.add(imem); port.bind(imem.socket);
        // RST-04 makes cycles 2/3 held even if raw hold is already low.
        // Keep reset asserted to produce a genuinely invalid load window.
        domain.schedule(sc_core::SC_ZERO_TIME, !wrong_window, true);
        std::vector<P::image_word> words{{0, 0x13}};
        if (mode == "short") words.push_back({4, 0x13});
        loader.stage(words);
        SC_THREAD(drive);
    }
    void drive() {
        try {
            for (unsigned cycle = 0; cycle <= 3; ++cycle) {
                if (cycle) { wait(domain.period()); domain.settle(cycle); }
                domain.publish(cycle, false);
            }
        } catch (const std::exception& error) {
            const std::string message = error.what();
            refused = message.find(wrong_window ? "two published" : "short/failed") != std::string::npos;
        }
        sc_core::sc_stop();
    }
};

int sc_main(int argc, char** argv) {
    try {
        kalam::adapters::require_admitted_runtime();
        check(argc == 2, "one memory case required");
        const std::string test = argv[1];
        const bool ut = test.rfind("ut", 0) == 0 || test == "validation";
        cci::cci_register_broker(new cci_utils::broker("Kalam memory integration"));
        auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
        if (test == "short" || test == "wrong_window" || test == "typed" || test == "status" || test == "timed") {
            failed_load probe("probe", test);
            sc_core::sc_start();
            check(probe.refused && !probe.loader.completed(), "failed boot never completes the image");
            check(probe.attempts == (test == "short" ? 2u : test == "wrong_window" ? 0u : 1u) &&
                  probe.loader.completed_words() == (test == "short" ? 1u : 0u), "short/window failure does not replay writes");
            check(probe.imem.functional_core().word(0) == (test == "wrong_window" ? 0u : 0x13u) &&
                  probe.imem.functional_core().word(1) == 0, "real partial image stays unexecuted");
            std::cout << "PLATFORM_MEMORY_PASS " << test << '\n'; return 0;
        }
        broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(test.find("16") != std::string::npos ? 16u : 1u));
        if (test == "param_mismatch")
            broker.set_preset_cci_value("soc.dmem_bytes", cci::cci_value(D::dmem_bytes == 256 ? 512u : 256u));
        if (test == "imem_mismatch")
            broker.set_preset_cci_value("soc.imem_bytes", cci::cci_value(D::imem_bytes == 256 ? 512u : 256u));
        P::memory_platform soc("soc", ut ? kalam::cpu::rung::ut : kalam::cpu::rung::lt);
        check(test != "param_mismatch", "mismatching generated profile was accepted");
        check(test != "imem_mismatch", "mismatching IMEM profile was accepted");
        check(soc.imem_core().size_bytes() == D::imem_bytes && soc.dmem_core().size_bytes() == D::dmem_bytes,
              "built memory sizes equal their generated profile");
        if (test == "late_profile") soc.dmem_bytes.set_value(D::dmem_bytes == 256 ? 512u : 256u);
        if (test == "late_quantum") soc.quantum_cycles.set_value(7u);
        if (test == "late_clock") soc.clock_hz.set_value(12500000u);
        data_forwarder forward("fixture");
        soc.cpu0.data.bind(forward.in); forward.out.bind(soc.dmem_view().socket);
        check(!soc.imem_core().ready() && !soc.dmem_core().ready(), "memory remains uninitialized at elaboration");
        if (test == "validation") {
            for (auto invalid : {std::vector<P::image_word>{{1, 0}}, {{D::imem_bytes, 0}}, {{0, 1}, {0, 2}}}) {
                bool refused = false;
                try { soc.loader.stage(invalid); } catch (const std::invalid_argument&) { refused = true; }
                check(refused && !soc.loader.staged(), "bad staging is refused without consuming the staging transaction");
            }
        }
        if (test != "missing") {
            soc.loader.stage(image());
            check(soc.loader.staged() && !soc.loader.completed() && !soc.imem_core().ready(),
                  "staging performs no memory write or initialization");
            bool duplicate_refused = false;
            try { soc.loader.stage(image()); } catch (const std::logic_error&) { duplicate_refused = true; }
            check(duplicate_refused, "repeated staging is refused");
        }
        const bool reset = test.find("reset") != std::string::npos;
        const bool hold = test.find("hold") != std::string::npos;
        bool held_checked = false;
        if (hold) {
            soc.domain.schedule(sc_core::sc_time(320, sc_core::SC_NS), true, true);
            soc.domain.schedule(sc_core::sc_time(480, sc_core::SC_NS), true, false);
            soc.domain.attach([&](auto edge, const auto&) {
                if (edge == 14) {
                    check(soc.imem_core().word(0) == image()[0].value && soc.dmem_core().word(0) == 0x80ff00a5,
                          "boot_hold preserves both actual memories");
                    held_checked = true;
                }
            });
        }
        if (reset) {
            soc.domain.schedule(sc_core::sc_time(800, sc_core::SC_NS), false, false);
            soc.domain.schedule(sc_core::sc_time(960, sc_core::SC_NS), true, false);
        }
        const unsigned budget = test == "budget" ? 3u : reset ? 30u : hold ? 28u : 20u;
        soc.cpu0.run_cycles(budget);
        sc_core::sc_start();
        check(test != "late_profile" && test != "late_quantum" && test != "late_clock", "late parameter mismatch was accepted");
        const auto& result = soc.cpu0.result();
        if (test == "missing") {
            check(!result.error.empty() && result.error.find("staged") != std::string::npos &&
                  result.fetches == 0 && !soc.loader.completed(), "missing image fails before the first fetch");
            bool late_refused = false;
            try { soc.loader.stage(image()); } catch (const std::logic_error&) { late_refused = true; }
            check(late_refused && !soc.loader.staged(), "an unstaged loader also refuses staging after elaboration");
        } else {
            if (!result.error.empty()) std::cout << "MEMORY_DIAGNOSTIC " << result.error << '\n';
            check(result.error.empty() && result.done && !result.stopped && soc.faults.empty(), "bounded real-memory run");
            soc.bindings.check();
            check(result.cycles == budget, "budget includes reset, hold and loading");
            if (test == "budget") {
                check(!soc.loader.completed() && result.fetches == 0 && result.retired == 0,
                      "budget can end before the load barrier without inventing execution");
            } else {
                check(soc.loader.completed() && soc.loader.completed_words() == image().size(), "one complete real IMEM load");
                check(soc.loader.load_time() == (ut ? sc_core::SC_ZERO_TIME : soc.domain.period() * 3.0),
                      "LT load occurs after a real wait to the admitted kernel cycle, including a large quantum");
                check(result.retired == (hold ? 15u : 10u), "actual program retirement across hold/reset");
                if (reset) {
                    check(soc.imem_core().word(0) == 0 && soc.dmem_core().word(0) == 0,
                          "reset erases the real memories without replaying boot");
                    check(soc.cpu0.state().halted && soc.cpu0.state().pc == 0, "CPU cannot re-execute the erased image");
                } else {
                    const auto& x = soc.cpu0.state().x;
                    check(x[3] == 0xffffffa5 && x[4] == 0xa5 && x[5] == 0xffff80ff && x[6] == 0x80ff && x[7] == 0xa5000000,
                          "real signed/unsigned subword loads and byte-lane stores");
                    check(soc.dmem_core().word(0) == 0x80ff00a5 && soc.dmem_core().word(1) == 0xa5000000,
                          "real DMEM state after closing-edge writes");
                    check(soc.cpu0.state().cause == kalam::cpu::halt_reason::ecall && (!hold || held_checked), "actual ECALL halt and held checkpoint");
                    for (const auto& word : image()) check(soc.imem_core().word(word.byte_address / 4) == word.value, "hold release keeps the boot image");
                }
                check(soc.domain.at(2).boot_hold && soc.domain.at(3).boot_hold &&
                      soc.domain.at(2).rst_n && soc.domain.at(3).rst_n && !soc.domain.at(5).boot_hold,
                      "two-frame boot window precedes the first instruction");
            }
            soc.domain.settle(result.cycles);
            bool late_refused = false;
            try { soc.loader.stage(image()); } catch (const std::logic_error&) { late_refused = true; }
            check(late_refused, "staging after execution is refused");
            check(soc.imem_bytes.is_locked() && soc.dmem_bytes.is_locked(), "chip memory sizes lock at elaboration");
            for (auto* view : {&soc.imem_view(), &soc.dmem_view()}) {
                check(view->identity().config_sha256 == D::config_sha256 && view->identity().variant == D::variant,
                      "memory gets the matching generated profile");
            }
            check(sc_core::sc_time_stamp() == (ut ? sc_core::SC_ZERO_TIME : soc.domain.period() * double(budget)), "actual selected-rung time");
        }
        std::cout << "PLATFORM_MEMORY_PASS " << test << '\n'; return 0;
    } catch (const std::exception& error) {
        const std::string test = argc == 2 ? argv[1] : "";
        const auto expected = test == "param_mismatch" || test == "late_profile" ? "soc.dmem_bytes" :
                              test == "imem_mismatch" ? "soc.imem_bytes" : test == "late_clock" ? "soc.clock_hz" :
                              test == "late_quantum" ? "soc.quantum_cycles" : "";
        if (*expected && std::string(error.what()).find(expected) != std::string::npos) {
            std::cout << "PLATFORM_MEMORY_REFUSED " << test << '\n'; return 0;
        }
        std::cerr << "PLATFORM_MEMORY_ASSERT: " << error.what() << '\n'; return 1;
    }
}
