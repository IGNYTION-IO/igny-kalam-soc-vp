// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-26
// Description : Platform test: GPIO and counters bound to the CPU.
// =============================================================================
// Real GPIO/counters with the real CPU. Fetch and address forwarding are explicit fixtures;
// no memory, KSB decoder, simctl or firmware execution is substituted here.
#include <kalam/platform/configuration.hpp>
#include <kalam/platform/ip_bindings.hpp>
#include <kalam/ip/gpio/gpio_views.hpp>
#include <cci/utils/broker.h>
#include <tlm_utils/simple_target_socket.h>
#include <memory>
#include <sstream>
#include <iostream>

namespace D = kalam::regs::generated;
static void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class fixture : public sc_core::sc_module {
public:
    tlm_utils::simple_target_socket<fixture> fetch{"fetch"}, data{"data"};
    tlm_utils::simple_initiator_socket<fixture> gpio{"gpio"}, counters{"counters"};
    unsigned fetches = 0, transactions = 0;
    // LUI; ADDI; SW GPIO.OUT; LW GPIO.OUT; ADDI counter base; two counter reads; ECALL.
    const std::vector<std::uint32_t> program{
        0x200000b7, 0x05a00113, 0x0020a023, 0x0000a183,
        0x10008213, 0x00022283, 0x00822303, 0x00000073};
    explicit fixture(sc_core::sc_module_name name) : sc_module(name) {
        fetch.register_b_transport(this, &fixture::instruction);
        data.register_b_transport(this, &fixture::access);
    }
    void instruction(tlm::tlm_generic_payload& gp, sc_core::sc_time&) {
        ++fetches;
        check(gp.is_read() && gp.get_data_length() == 4 && gp.get_address() / 4 < program.size(),
              "fixture fetch shape and range");
        const auto word = program.at(gp.get_address() / 4);
        for (unsigned i = 0; i < 4; ++i) gp.get_data_ptr()[i] = word >> (8 * i);
        gp.set_response_status(tlm::TLM_OK_RESPONSE);
    }
    void access(tlm::tlm_generic_payload& gp, sc_core::sc_time& delay) {
        ++transactions;
        const auto address = gp.get_address();
        const bool to_gpio = address >= D::soc_gpio0.base && address < D::soc_gpio0.base + 256;
        const bool to_counter = address >= D::soc_cnt0.base && address < D::soc_cnt0.base + 256;
        check(to_gpio || to_counter, "fixture forwards only the two explicit peripheral windows");
        gp.set_address(address - (to_gpio ? D::soc_gpio0.base : D::soc_cnt0.base));
        try {
            if (to_gpio) gpio->b_transport(gp, delay); else counters->b_transport(gp, delay);
        } catch (...) { gp.set_address(address); throw; }
        gp.set_address(address);
    }
};

// Publish beyond the known horizon without a CPU synchronization callback.
// This makes the IP's autonomous reset wakeup observable independently of the
// extra RST-04 control boundary in the CPU-driven reset test.
class rearm_probe : public sc_core::sc_module {
public:
    kalam::platform::execution_domain domain{25000000, 16};
    kalam::ip::sticky_fault_sink faults;
    kalam::ip::gpio::lt gpio{"gpio0", D::soc_gpio0, kalam::platform::generated_identity(), domain, faults, domain.period()};
    kalam::platform::ip_bindings bindings{domain, faults};
    tlm_utils::simple_initiator_socket<rearm_probe> bus{"bus"};
    SC_HAS_PROCESS(rearm_probe);
    explicit rearm_probe(sc_core::sc_module_name name) : sc_module(name) {
        bus.bind(gpio.socket); bindings.add(gpio);
        domain.schedule(sc_core::SC_ZERO_TIME, true, false);
        domain.schedule(domain.period() * 4, false, false);
        SC_THREAD(run);
    }
    void run() {
        for (unsigned c = 0; c < 6; ++c) {
            domain.publish(c, false);
            if (c == 4) {
                unsigned char bytes[4]{0x5a, 0, 0, 0};
                kalam::access_status status;
                tlm::tlm_generic_payload gp; gp.set_extension(&status);
                gp.set_command(tlm::TLM_WRITE_COMMAND); gp.set_address(0);
                gp.set_data_ptr(bytes); gp.set_data_length(4); gp.set_streaming_width(4);
                auto delay = sc_core::SC_ZERO_TIME;
                bus->b_transport(gp, delay); gp.clear_extension<kalam::access_status>();
                check(gp.is_response_ok(), "rearm probe writes the real GPIO");
            }
            wait(domain.period()); domain.settle(c + 1);
        }
        check(gpio.functional_core().gpio_o() == 0x5a, "GPIO is nonzero before reset");
        domain.publish(6, false); domain.publish(7, false);
        wait(domain.period()); wait(sc_core::SC_ZERO_TIME);
        check(gpio.functional_core().gpio_o() == 0 && faults.empty(),
              "publication re-arms real GPIO reset at its closing edge without explicit settlement");
        sc_core::sc_pause();
    }
};

class bench : public kalam::platform::skeleton {
public:
    kalam::ip::sticky_fault_sink faults;
    std::unique_ptr<kalam::ip::gpio::ut> gpio_ut;
    std::unique_ptr<kalam::ip::gpio::lt> gpio_lt;
    std::unique_ptr<kalam::ip::counters::ut> cnt_ut;
    std::unique_ptr<kalam::ip::counters::lt> cnt_lt;
    std::unique_ptr<kalam::platform::ip_bindings> bindings;
    std::string test;
    bool held_observed = false;
    bench(sc_core::sc_module_name name, bool ut, std::string which)
        : skeleton(name, ut ? kalam::cpu::rung::ut : kalam::cpu::rung::lt), test(std::move(which)) {
        const auto identity = kalam::platform::generated_identity();
        if (ut) {
            gpio_ut = std::make_unique<kalam::ip::gpio::ut>("gpio0", D::soc_gpio0, identity, faults);
            cnt_ut = std::make_unique<kalam::ip::counters::ut>("cnt0", D::soc_cnt0, identity, faults);
        } else {
            gpio_lt = std::make_unique<kalam::ip::gpio::lt>("gpio0", D::soc_gpio0, identity, domain, faults, domain.period());
            cnt_lt = std::make_unique<kalam::ip::counters::lt>("cnt0", D::soc_cnt0, identity, domain, faults, domain.period());
        }
        domain.schedule(sc_core::SC_ZERO_TIME, true, false);
        if (test == "ut_stop_reset") {
            domain.schedule(sc_core::sc_time(200, sc_core::SC_NS), false, false);
        } else if (test.find("hold") != std::string::npos || test.find("reset") != std::string::npos) {
            domain.schedule(sc_core::sc_time(240, sc_core::SC_NS), test.find("hold") != std::string::npos,
                            test.find("hold") != std::string::npos);
            domain.schedule(sc_core::sc_time(400, sc_core::SC_NS), true, false);
        }
        // This observer deliberately runs before the IP settlement adapter.
        if (test.find("stop") != std::string::npos || test == "fault") {
            domain.add_commit_barrier(D::soc_gpio0.base, std::uint64_t(D::soc_gpio0.base) + 4);
            domain.attach([this](auto edge, const auto&) {
                if (edge != 7) return;
                if (test == "fault") faults.fault({kalam::ip::fault_kind::model_fault, "soc.gpio0",
                                                   "INJECTED", "explicit sticky fault probe", 4});
                else domain.request_stop(7);
            });
        }
        bindings = std::make_unique<kalam::platform::ip_bindings>(domain, faults);
        if (ut) {
            bindings->add(*gpio_ut);
            if (test == "ut_erased") {
                kalam::ip::ut_view_base& erased = *cnt_ut;
                bindings->add(erased);
            } else bindings->add(*cnt_ut);
        }
        else { bindings->add(*gpio_lt); bindings->add(*cnt_lt); }
        bool duplicate_refused = false;
        try { if (ut) bindings->add(*cnt_ut); else bindings->add(*cnt_lt); }
        catch (const std::invalid_argument&) { duplicate_refused = true; }
        check(duplicate_refused, "duplicate participant registration is refused");
        domain.attach([this](auto edge, const auto&) {
            if (edge < 9 || edge > 12) return;
            if (test.find("hold") == std::string::npos && test.find("reset") == std::string::npos) return;
            check(counter().cycle().value == 0 && counter().instret().value == 0,
                  "real counter clears during synchronized hold/reset");
            check(gpio_value() == (test.find("hold") != std::string::npos ? 0x5au : 0u),
                  "hold preserves GPIO while reset clears it");
            held_observed = true;
        });
    }
    kalam::ip::view_base& gpio_view() { return gpio_ut ? static_cast<kalam::ip::view_base&>(*gpio_ut) : *gpio_lt; }
    kalam::ip::view_base& counter_view() { return cnt_ut ? static_cast<kalam::ip::view_base&>(*cnt_ut) : *cnt_lt; }
    const kalam::ip::counters::core& counter() const { return cnt_ut ? cnt_ut->functional_core() : cnt_lt->functional_core(); }
    std::uint32_t gpio_value() const { return gpio_ut ? gpio_ut->functional_core().gpio_o() : gpio_lt->functional_core().gpio_o(); }
};

int sc_main(int argc, char** argv) {
    try {
        check(argc == 2, "one integration case required");
        const std::string test = argv[1];
        const bool ut = test.rfind("ut", 0) == 0;
        if (test == "invalid_param")
            sc_core::sc_report_handler::set_actions("kalam/config/refused", sc_core::SC_ERROR, sc_core::SC_DISPLAY);
        cci::cci_register_broker(new cci_utils::broker("Kalam peripheral integration"));
        auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
        broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(test.find("16") != std::string::npos || test == "fault" ? 16u : 1u));
        if (test == "invalid_param") broker.set_preset_cci_value("soc.gpio0.gpio_width", cci::cci_value(16u));
        if (test == "lt_rearm") {
            rearm_probe probe("soc"); sc_core::sc_start();
            std::cout << "PLATFORM_IP_PASS " << test << '\n'; return 0;
        }
        bench soc("soc", ut, test);
        fixture target("fixture");
        soc.cpu0.fetch.bind(target.fetch); soc.cpu0.data.bind(target.data);
        target.gpio.bind(soc.gpio_view().socket); target.counters.bind(soc.counter_view().socket);
        const bool reload = test.find("stop") == std::string::npos &&
                            (test.find("hold") != std::string::npos || test.find("reset") != std::string::npos);
        soc.cpu0.run_cycles(reload ? 22 : 14);
        sc_core::sc_start();
        const auto& result = soc.cpu0.result();
        if (!result.error.empty()) std::cout << "CPU_RUN_DIAGNOSTIC " << result.error << '\n';
        if (test == "fault" || test == "invalid_param") {
            check(!result.error.empty() && result.done && !result.stopped, "sticky faults and bad IP parameters fail the CPU run");
            check(result.error.find(test == "fault" ? "INJECTED" : "gpio_width") != std::string::npos,
                  "platform preserves the sticky/configuration cause");
            check(test != "invalid_param" || target.transactions == 0, "invalid IP config fails before bus access");
        } else {
            check(result.error.empty() && result.done && soc.faults.empty(), "real-IP integration completes without a fault");
            soc.bindings->check();
            const bool stopped = test.find("stop") != std::string::npos;
            const auto retirement = stopped ? 3u : 7u;
            check(result.stopped == stopped && result.cycles == (stopped ? 7u : reload ? 22u : 14u), "bounded integration stop/budget");
            check(soc.gpio_value() == 0x5a && soc.counter().instret().value == retirement,
                  "real store and each retirement commit once, including the stop edge");
            check(soc.counter().cycle().value == (ut ? retirement : stopped ? 3u : reload ? (test.find("reset") != std::string::npos ? 8u : 10u) : 10u),
                  "real UT instruction count versus LT halted clocks");
            if (!stopped) {
                check(soc.cpu0.state().x[3] == 0x5a && soc.cpu0.state().x[5] == 5 && soc.cpu0.state().x[6] == 6,
                      "CPU reads real GPIO and pre-edge counter values through TLM");
                check(soc.cpu0.state().halted && soc.cpu0.state().cause == kalam::cpu::halt_reason::ecall,
                      "halt remains distinct from stop");
                check(!reload || soc.held_observed, "hold/reset checkpoint was exercised");
                check(result.retired == (reload ? 11u : 7u), "CPU aggregate retirements across a reload");
            } else check(soc.domain.exit_code() == 7 && soc.cpu0.state().pc == 12, "fixture stop runs no next instruction");
            soc.domain.settle(result.cycles);
            check(soc.counter().instret().value == retirement, "repeated final settlement does not duplicate retirement");
            bool late_refused = false;
            try { if (ut) soc.bindings->add(*soc.gpio_ut); else soc.bindings->add(*soc.gpio_lt); }
            catch (const std::logic_error&) { late_refused = true; }
            check(late_refused, "binding after elaboration is refused");
            check(sc_core::sc_time_stamp() == (ut ? sc_core::SC_ZERO_TIME : soc.domain.period() * double(result.cycles)), "integration rung time");
            std::vector<std::pair<std::uint64_t, std::uint32_t>> outputs;
            for (const auto& event : soc.gpio_view().delivery_log())
                if (event.record.port == kalam::ip::gpio::out_port_gpio_o)
                    outputs.emplace_back(event.at.value(), event.record.value);
            const auto ticks = ut ? 0 : soc.domain.period().value();
            std::vector<std::pair<std::uint64_t, std::uint32_t>> expected_outputs{{0, 0}, {7 * ticks, 0x5a}};
            if (reload && test.find("reset") != std::string::npos) {
                expected_outputs.emplace_back(9 * ticks, 0);
                expected_outputs.emplace_back(17 * ticks, 0x5a);
            }
            check(outputs == expected_outputs, "real GPIO records retain their closing-edge timestamps");
            check(ut && !stopped ? !soc.counter_view().deviations().empty() : soc.counter_view().deviations().empty(),
                  "UT CYCLE reads retain the IP's declared deviation");
            for (auto* view : {&soc.gpio_view(), &soc.counter_view()}) {
                check(view->identity().config_sha256 == D::config_sha256 && view->identity().label == D::label &&
                      view->identity().variant == D::variant, "generated configuration identity reaches each real IP");
                std::ostringstream stats; view->write_stats(stats);
                check(stats.str().find(D::config_sha256) != std::string::npos, "IP statistics carry the full generated identity");
                check(view->abstraction.is_locked(), "real IP parameters locked");
            }
        }
        std::cout << "PLATFORM_IP_PASS " << test << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "PLATFORM_IP_ASSERT: " << error.what() << '\n'; return 1;
    }
}
