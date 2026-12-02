// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : rtl.cpp
// Created     : 2026-11-27
// Description : KSB pin adapter tests against GPIO and counters.
// =============================================================================
#include "bus_master_wrapper.hpp"
#include <kalam/adapters/ksb_pins.hpp>
#include <kalam/ip/gpio/gpio_views.hpp>
#include <kalam/ip/counters/counters_views.hpp>
#include <kalam/regs/generated/banks.hpp>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace sc_core;
using namespace kalam::ip;
namespace D = kalam::regs::generated;

namespace {
std::uint32_t load(unsigned address) { return 0x01000000u | address; }
std::uint32_t store(unsigned address, unsigned data) { return 0xf2000000u | (data << 16) | address; }

struct bench : sc_module {
    sc_clock clock{"clock", sc_time(40, SC_NS), 0.5, sc_time(40, SC_NS), true};
    sc_signal<bool> reset{"reset"}, hold{"hold"}, halt{"halt"}, re{"re"}, we{"we"}, valid{"valid"};
    sc_signal<sc_dt::sc_uint<32>> instruction{"instruction"}, address{"address"}, data{"data"}, response{"response"}, captured{"captured"};
    sc_signal<sc_dt::sc_uint<4>> enables{"enables"};
    sc_signal<sc_dt::sc_uint<8>> fetch{"fetch"};
    scripted_control frame{{false, false, false}};
    sticky_fault_sink faults;
    std::unique_ptr<view_base> target;
    std::unique_ptr<kalam::adapters::ksb_pins> bridge;
    std::unique_ptr<kalam::rtl::bus_master_wrapper> master;
    std::vector<std::uint32_t> program;
    bool counter, untimed, reverse, passed = false;
    std::uint64_t accesses = 0, reads = 0, writes = 0, holes = 0, peeks_before_low = 0, transient_low = 0;

    kalam::adapters::pure_ksb_reader reader(const kalam::regs::bank& bank) {
        return [this, &bank](std::uint32_t address) {
            const auto pc = fetch.read().to_uint();
            if (counter && address == 0 && pc < program.size() && program[pc] == load(4)) ++transient_low;
            return kalam::adapters::register_reader(bank)(address);
        };
    }

    bench(sc_module_name name, bool count, bool ut, bool rev)
        : sc_module(name), counter(count), untimed(ut), reverse(rev) {
        frame.set_from(1, {true, false, false});
        frame.set_from(13, {false, false, false});
        frame.set_from(15, {true, false, false});
        if (!counter) { frame.set_from(18, {true, true, false}); frame.set_from(20, {true, false, false}); }
        const config_identity identity{KALAM_CONFIG_LABEL, KALAM_CONFIG_HASH, false};
        auto make_master = [&] { master = std::make_unique<kalam::rtl::bus_master_wrapper>("master"); };
        if (reverse) make_master();
        if (counter) {
            if (ut) {
                auto t = std::make_unique<counters::ut>("target", D::soc_cnt0, identity, faults);
                bridge = std::make_unique<kalam::adapters::ksb_pins>("bridge", *t, frame, faults, sc_time(40, SC_NS), reader(t->functional_core().registers()));
                target = std::move(t);
            } else {
                auto t = std::make_unique<counters::lt>("target", D::soc_cnt0, identity, frame, faults, sc_time(40, SC_NS));
                bridge = std::make_unique<kalam::adapters::ksb_pins>("bridge", *t, frame, faults, sc_time(40, SC_NS), reader(t->functional_core().registers()));
                target = std::move(t);
            }
            program = {load(4), load(4), load(0), load(4), load(0), load(4), 0};
        } else {
            if (ut) {
                auto t = std::make_unique<gpio::ut>("target", D::soc_gpio0, identity, faults);
                bridge = std::make_unique<kalam::adapters::ksb_pins>("bridge", *t, frame, faults, sc_time(40, SC_NS), reader(t->functional_core().registers()));
                target = std::move(t);
            } else {
                auto t = std::make_unique<gpio::lt>("target", D::soc_gpio0, identity, frame, faults, sc_time(40, SC_NS));
                bridge = std::make_unique<kalam::adapters::ksb_pins>("bridge", *t, frame, faults, sc_time(40, SC_NS), reader(t->functional_core().registers()));
                target = std::move(t);
            }
            program = {0, store(0, 0x5a), load(0), store(0x14, 3), load(0), store(4, 0xa5), load(4), load(0x18), load(0x0c), store(8, 0xff), load(0), 0};
        }
        if (!reverse) make_master();
        bridge->clk(clock); bridge->rst_n(reset); bridge->boot_hold(hold); bridge->halted(halt);
        bridge->ksb_addr(address); bridge->ksb_re(re); bridge->ksb_we(we); bridge->ksb_be(enables);
        bridge->ksb_wdata(data); bridge->ksb_rdata(response);
        master->clk(clock); master->rst_n(reset); master->boot_hold(hold); master->halted_i(halt);
        master->instruction_i(instruction); master->ksb_rdata(response); master->fetch_addr_o(fetch);
        master->ksb_addr(address); master->ksb_re(re); master->ksb_we(we); master->ksb_be(enables);
        master->ksb_wdata(data); master->captured_o(captured); master->captured_valid_o(valid);
        if (reverse) { SC_THREAD(check); SC_THREAD(fetch_program); }
        else { SC_THREAD(fetch_program); SC_THREAD(check); }
    }
    void settle() { for (unsigned i = 0; i < 16; ++i) wait(SC_ZERO_TIME); }
    void fetch_program() {
        while (true) {
            // Force an intermediate read of LO during fetch/decode settling. It
            // must never create a read receipt when the final instruction reads HI.
            instruction.write(load(0));
            wait(SC_ZERO_TIME);
            const auto pc = fetch.read().to_uint();
            instruction.write(pc < program.size() ? program[pc] : 0);
            wait(fetch.value_changed_event());
        }
    }
    const counters::core& counter_core() const {
        if (untimed) return static_cast<counters::ut&>(*target).functional_core();
        return static_cast<counters::lt&>(*target).functional_core();
    }
    const gpio::core& gpio_core() const {
        if (untimed) return static_cast<gpio::ut&>(*target).functional_core();
        return static_cast<gpio::lt&>(*target).functional_core();
    }
    void assert_that(bool condition, const char* text, unsigned edge) {
        if (!condition) throw std::runtime_error(std::string("KSB_ASSERT ") + text + " edge=" + std::to_string(edge));
    }
    void check() {
        try {
            std::uint32_t out = 0, oe = 0;
            std::uint64_t cycles = 0;
            bool latched = false;
            for (unsigned edge = 1; edge <= 29; ++edge) {
                wait(clock.posedge_event());
                // SystemC inputs still carry the word that RTL captures on this
                // edge; native outputs change only in subsequent update phases.
                const bool read = re.read(), write = we.read();
                const auto addr = address.read().to_uint(), value = data.read().to_uint();
                const auto ctrl = frame.at(edge - 1);
                std::uint32_t expected = 0;
                if (counter && read) expected = addr == 0 ? static_cast<std::uint32_t>(cycles) : 0;
                if (!counter && read) expected = addr == 0 ? out : addr == 4 ? oe : 0;
                if (!ctrl.rst_n) { out = oe = 0; cycles = 0; latched = false; }
                else {
                    if (read || write) {
                        ++accesses;
                        if (read) { ++reads; if (!counter && addr == 0x18) ++holes; }
                        if (write) ++writes;
                        if (counter && read && addr == 0) latched = true;
                        if (!counter && write) {
                            if (addr == 0) out = value;
                            else if (addr == 4) oe = value;
                            else if (addr == 0x14) out ^= value;
                        }
                    }
                    if (!untimed && !ctrl.boot_hold) ++cycles;
                    if (ctrl.boot_hold) cycles = 0;
                }
                settle();
                assert_that(!bridge->failed(), bridge->failure_code().c_str(), edge);
                assert_that(faults.empty(), "typed target fault", edge);
                assert_that(valid.read() == read, "captured read-valid", edge);
                if (read) assert_that(captured.read().to_uint() == expected, "RTL closing-edge read word", edge);
                if (counter) {
                    assert_that(counter_core().cycle().value == cycles, "counter value", edge);
                    assert_that(counter_core().cycle().latched == latched, "read receipt only at closing edge", edge);
                    if (!latched) peeks_before_low += bridge->stats.peeks;
                } else {
                    assert_that(gpio_core().gpio_o() == out, "GPIO closing-edge write", edge);
                    assert_that(gpio_core().gpio_oe() == oe, "GPIO byte value", edge);
                }
                const auto next = frame.at(edge);
                reset.write(next.rst_n); hold.write(next.boot_hold);
                halt.write(!counter && edge >= 9 && edge < 11);
            }
            assert_that(accesses > 6 && bridge->stats.transports == accesses, "one TLM access per final cycle", 29);
            assert_that(bridge->stats.reads == reads && bridge->stats.writes == writes, "adapter access counts", 29);
            assert_that(target->eng().stats().reads == reads - holes && target->eng().stats().writes == writes,
                        "target access counts exclude delta glitches", 29);
            assert_that(!counter || peeks_before_low > 0, "pure intermediate LO peek exercised", 29);
            assert_that(!counter || transient_low > 0, "transient LO before final HI was peeked", 29);
            passed = true;
            std::cout << "KSB_RTL_PASS target=" << target->ip_kind() << " rung=" << target->rung()
                      << " accesses=" << accesses << " peeks=" << bridge->stats.peeks << " transient_lo=" << transient_low
                      << " zero_delay=true\n";
        } catch (const std::exception& e) { std::cerr << e.what() << '\n'; }
        sc_stop();
    }
};
}

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam RTL pin broker"));
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    const std::string mode = argc == 2 ? argv[1] : "gpio_lt";
    bench test("test", mode.find("counter") != std::string::npos,
               mode.find("_ut") != std::string::npos, mode.find("reverse") != std::string::npos);
    sc_start(1200, SC_NS);
    return test.passed ? 0 : 1;
}
