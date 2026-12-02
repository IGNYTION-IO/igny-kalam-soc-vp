// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-27
// Description : Platform test: CPU, memories, decoder, GPIO and counters.
// =============================================================================
// Real CPU/IMEM/DMEM/decoder/GPIO/counters: no forwarding or device fixture.
#include <kalam/platform/decoded_platform.hpp>
#include <cci/utils/broker.h>
#include <iostream>
#include <sstream>

namespace P = kalam::platform;
namespace D = kalam::regs::generated;
static void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

static std::uint32_t imm(unsigned rd, unsigned rs, unsigned funct, int value, unsigned opcode = 0x13) {
    return (std::uint32_t(value) & 0xfff) << 20 | rs << 15 | funct << 12 | rd << 7 | opcode;
}
static void address(std::vector<std::uint32_t>& words, unsigned reg, std::uint32_t value) {
    const auto high = (std::uint64_t(value) + 0x800) & 0xfffff000;
    words.push_back(std::uint32_t(high) | reg << 7 | 0x37);
    words.push_back(imm(reg, reg, 0, int(value - std::uint32_t(high))));
}
static std::uint32_t load(unsigned rd, unsigned base, unsigned off = 0) { return imm(rd, base, 2, int(off), 3); }
static std::uint32_t store(unsigned src, unsigned base) { return src << 20 | base << 15 | 2u << 12 | 0x23; }
static std::vector<P::image_word> image(const std::vector<std::uint32_t>& words) {
    std::vector<P::image_word> result;
    for (unsigned i = 0; i < words.size(); ++i) result.push_back({4 * i, words[i]});
    return result;
}
static const kalam::ip::counters::core& counter(kalam::ip::view_base& view) {
    if (auto* ut = dynamic_cast<kalam::ip::counters::ut*>(&view)) return ut->functional_core();
    return dynamic_cast<kalam::ip::counters::lt&>(view).functional_core();
}
static unsigned free_slot() {
    for (unsigned slot = 0; slot < 16; ++slot) {
        bool occupied = false;
        for (auto* bank : D::peripheral_banks) occupied |= bank->slot == slot;
        if (!occupied) return slot;
    }
    throw std::runtime_error("test profile needs a free slot");
}

int sc_main(int argc, char** argv) {
    try {
        check(argc == 2, "one decoder case required");
        const std::string test = argv[1];
        const bool ut = test.rfind("ut", 0) == 0;
        cci::cci_register_broker(new cci_utils::broker("Kalam decoded integration"));
        auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
        broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(test.find("16") != std::string::npos ? 16u : 1u));
        P::decoded_platform soc("soc", ut ? kalam::cpu::rung::ut : kalam::cpu::rung::lt);
        if (!ut) {
            bool duplicate_refused = false;
            try { soc.bindings.add(dynamic_cast<kalam::ip::lt_view_base&>(soc.decoder_view())); }
            catch (const std::invalid_argument& error) { duplicate_refused = std::string(error.what()).find("already bound") != std::string::npos; }
            check(duplicate_refused, "LT decoder is already registered with the participant adapter");
        }
        const bool unavailable = test.find("unavailable") != std::string::npos;
        const bool hold = test.find("hold") != std::string::npos;
        const bool reset = test.find("reset") != std::string::npos;
        const bool memory = test.find("memory") != std::string::npos || reset;
        std::vector<std::uint32_t> words;
        unsigned cycle_value = 0, instret_value = 0;
        std::vector<std::pair<std::string, unsigned>> gpio_stores;
        if (unavailable) {
            address(words, 1, D::soc_spim0.base);
            words.push_back(load(2, 1));
        } else if (memory) {
            words = {0x100000b7, 0x80ff0137, 0x0a510113, 0x0020a023, 0x00008183,
                     0x0000c203, 0x00209283, 0x0020d303, 0x003083a3, 0x0040a383, 0x00000073};
        } else {
            address(words, 1, 0x10000000); words.push_back(imm(2, 0, 0, 0x5a)); words.push_back(store(2, 1));
            address(words, 3, 0x1fff0000); words.push_back(load(4, 3));
            address(words, 5, D::soc_gpio0.base); gpio_stores.emplace_back("soc.gpio0", words.size()); words.push_back(store(2, 5));
            address(words, 5, D::soc_gpio0.base | 0x0abc0000); words.push_back(load(6, 5));
            for (auto* bank : D::peripheral_banks) {
                if (std::string(bank->ip) != "gpio" || std::string(bank->instance) == "soc.gpio0") continue;
                address(words, 5, bank->base); gpio_stores.emplace_back(bank->instance, words.size());
                words.push_back(store(2, 5)); words.push_back(load(10, 5));
            }
            for (auto location : {0u, 0x30000000u, 0x20000000u + free_slot() * 256}) {
                address(words, 1, location); words.push_back(load(7, 1)); words.push_back(store(2, 1));
            }
            address(words, 1, D::soc_cnt0.base);
            cycle_value = words.size(); words.push_back(load(8, 1));
            instret_value = words.size(); words.push_back(load(9, 1, 8));
            words.push_back(0x00000073);
        }
        soc.loader.stage(image(words));
        bool held_checked = false;
        if (hold) {
            soc.domain.schedule(sc_core::sc_time(320, sc_core::SC_NS), true, true);
            soc.domain.schedule(sc_core::sc_time(480, sc_core::SC_NS), true, false);
            soc.domain.attach([&](auto edge, const auto&) {
                if (edge == 14) {
                    check(soc.dmem_core().word(0) == 0x5a, "hold preserves routed DMEM write");
                    check(counter(soc.peripheral_view("soc.cnt0")).instret().value == 0, "hold clears the real counter");
                    held_checked = true;
                }
            });
        }
        if (reset) {
            soc.domain.schedule(sc_core::sc_time(800, sc_core::SC_NS), false, false);
            soc.domain.schedule(sc_core::sc_time(960, sc_core::SC_NS), true, false);
        }
        const unsigned retired = words.size() - 1;
        const unsigned budget = reset ? 30 : unsigned(words.size()) + (hold ? 14u : 5u) + 4u;
        soc.cpu0.run_cycles(budget);
        sc_core::sc_start();
        const auto& result = soc.cpu0.result();
        if (unavailable) {
            check(result.done && !result.error.empty() && result.error.find("IP_NOT_IMPLEMENTED") != std::string::npos &&
                  !soc.cpu0.state().halted && result.retired == 2, "occupied missing model fails without inventing an ISA halt or device answer");
            check(result.error.find("tlm=TLM_GENERIC_ERROR_RESPONSE") != std::string::npos &&
                  result.error.find("category=" + std::to_string(unsigned(kalam::access_status::category::blocked))) != std::string::npos,
                  "unavailable connection preserves standard and typed refusal provenance");
        } else {
            if (!result.error.empty()) std::cout << "DECODER_DIAGNOSTIC " << result.error << '\n';
            check(result.done && result.error.empty() && soc.faults.empty() && !result.stopped, "bounded decoded run uses real targets");
            check(soc.loader.completed() && result.cycles == budget && result.retired == retired + (hold ? 5u : 0u),
                  "decoded boot and retirement budget");
            const auto& cnt = counter(soc.peripheral_view("soc.cnt0"));
            if (reset) {
                check(soc.imem_core().word(0) == 0 && soc.dmem_core().word(0) == 0 && cnt.instret().value == 0,
                      "one reset frame clears real memory and counters across the decoder graph");
                check(cnt.cycle().value == (ut ? 0u : 2u), "halted clocks after reset retain the selected counter abstraction");
            } else {
                check(cnt.instret().value == retired && cnt.cycle().value == (ut ? retired : budget - (hold ? 14u : 5u)),
                      "counter binding sees all routed retirements and halted clocks");
                if (memory) {
                    const auto& x = soc.cpu0.state().x;
                    check(x[3] == 0xffffffa5 && x[4] == 0xa5 && x[5] == 0xffff80ff && x[6] == 0x80ff && x[7] == 0xa5000000,
                          "real decoder preserves subword data and byte enables");
                } else {
                    const auto& x = soc.cpu0.state().x;
                    check(x[4] == 0x5a && x[6] == 0x5a && x[7] == 0 && x[8] == cycle_value && x[9] == instret_value,
                          "real DMEM/GPIO aliases, unmapped values and pre-edge counter reads");
                    check(soc.imem_core().word(0) == words[0] && soc.dmem_core().word(0) == 0x5a,
                          "IMEM-region and other unmapped stores do not corrupt real targets");
                    const auto& stats = soc.decoder_view().eng().stats();
                    check(stats.reads == 3 && stats.writes == 3, "decoder counts only the three unmapped read/store pairs");
                    for (const auto& [name, index] : gpio_stores) {
                        bool output_seen = false;
                        for (const auto& event : soc.peripheral_view(name).delivery_log())
                            if (event.record.port == kalam::ip::gpio::out_port_gpio_o && event.record.value == 0x5a) {
                                check(event.at == (ut ? sc_core::SC_ZERO_TIME : soc.domain.period() * double((hold ? 14u : 5u) + index + 1)),
                                      "routed GPIO output carries its closing-edge timestamp"); output_seen = true;
                            }
                        check(output_seen, "each generated GPIO routes to its own real model");
                    }
                    check(gpio_stores.size() == 1 || x[10] == 0x5a, "added GPIO read returns its real stored value");
                    check(!hold || held_checked, "held checkpoint reached");
                }
            }
            check(soc.cpu0.state().halted, "architectural halt is separate from a nonexistent EXIT");
            check(soc.imem_core().size_bytes() == D::imem_bytes && soc.dmem_core().size_bytes() == D::dmem_bytes,
                  "decoder uses actual generated memory sizes");
            soc.domain.settle(result.cycles);
            check(cnt.instret().value == (reset ? 0 : retired), "repeated decoded settlement does not duplicate retirement");
            check(sc_core::sc_time_stamp() == (ut ? sc_core::SC_ZERO_TIME : soc.domain.period() * double(budget)), "decoded rung time");
        }
        for (auto* bank : D::peripheral_banks) check(soc.address_map().occupied(bank->slot), "every generated occupied slot remains occupied");
        check(soc.address_map().dmem_bytes() == D::dmem_bytes, "DMEM alias mask follows its own generated size");
        for (auto* view : {&soc.decoder_view(), &soc.imem_view(), &soc.dmem_view()})
            check(view->identity().config_sha256 == D::config_sha256 && view->identity().variant == D::variant, "decoded graph keeps generated identity");
        unsigned unavailable_count = 0;
        for (auto* bank : D::peripheral_banks) {
            if (std::string(bank->ip) == "gpio" || std::string(bank->ip) == "counters" || std::string(bank->ip) == "simctl") {
                auto& view = soc.peripheral_view(bank->instance);
                check(std::string(view.name()) == bank->instance, "each supported generated instance is constructed at its physical name");
                check(view.identity().config_sha256 == D::config_sha256 && view.identity().variant == D::variant,
                      "every peripheral keeps generated identity");
            } else {
                ++unavailable_count;
                check(std::find(soc.unavailable_peripherals().begin(), soc.unavailable_peripherals().end(), bank) !=
                      soc.unavailable_peripherals().end(), "each unimplemented occupied instance is disclosed");
            }
        }
        check(soc.unavailable_peripherals().size() == unavailable_count, "availability list exactly matches the constructed partial graph");
        std::cout << "PLATFORM_DECODER_PASS " << test << '\n'; return 0;
    } catch (const std::exception& error) {
        std::cerr << "PLATFORM_DECODER_ASSERT: " << error.what() << '\n'; return 1;
    }
}
