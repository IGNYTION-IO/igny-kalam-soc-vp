// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views_test.cpp
// Created     : 2026-11-27
// Description : SPI master UT and LT view tests over TLM.
// =============================================================================
// SPI master UT and LT views over TLM with transaction-level devices: chip-select changes and
// transfers reach the selected device at their edge time; BUSY lasts 16 x (CLKDIV + 1) clocks at
// LT and is never observed at UT; a reply recorded mid-advance by a decoupled initiator is sampled
// at the completion edge; an unselected transfer receives 0; UT and LT give the same function; the
// parameters refuse unsupported values. Expected values are typed by hand from Spec v1.2.1 (section 8
// SPI master table, SPIM-01 to SPIM-07, section 3) and Kalam IP contract 3 (C5, C8, C9, E6, R2).
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/spim/spim_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <deque>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace M = kalam::ip::spim;
namespace D = kalam::regs::generated;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false};
constexpr std::uint32_t CTRL = 0x00, CLKDIV = 0x04, TXDATA = 0x08, RXDATA = 0x0C, STATUS = 0x10;
constexpr std::uint32_t EN = 1u << 0, CPHA = 1u << 1, CPOL = 1u << 2, LSB = 1u << 3,
                        CS_ASSERT = 1u << 4, CS_SEL = 1u << 5;
constexpr std::uint32_t BUSY = 1u << 0, RX_VALID = 1u << 1;

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }

scripted_control make_frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST, no_cycle - 1);
    for (const auto& [c, s] : changes) f.set_from(c, s);
    return f;
}

std::string stats_of(const view_base& v) {
    std::ostringstream o;
    v.write_stats(o);
    return o.str();
}

bool has(const std::string& s, const std::string& want) {
    if (s.find(want) != std::string::npos) return true;
    std::fprintf(stderr, "  missing %s in %s\n", want.c_str(), s.c_str());
    return false;
}

bool fired(const view_base& v, const std::string& id) {
    for (const auto& d : v.deviations())
        if (d == id) return true;
    return false;
}

// A device that records what reaches it, with the time each event takes effect, and answers from
// a queue (0xFF once the queue is empty), or with a function of MOSI.
struct probe final : sc_module, M::spi_device_if {
    sc_export<M::spi_device_if> spi{"spi"};
    std::vector<std::pair<sc_time, bool>> selects;
    struct seen { sc_time at; std::uint8_t mosi; bool cpol, cpha; sc_time duration, clock; std::uint32_t half; };
    std::vector<seen> frames;
    std::deque<std::uint8_t> replies;
    std::uint8_t (*answer)(std::uint8_t) = nullptr;
    explicit probe(sc_module_name n) : sc_module(n) { spi.bind(*this); }
    void chip_select(bool s, const sc_time& d) override { selects.emplace_back(sc_time_stamp() + d, s); }
    std::uint8_t transfer(const M::spi_frame& f, const sc_time& d) override {
        frames.push_back({sc_time_stamp() + d, f.mosi, f.cpol, f.cpha, f.duration, f.clock, f.half});
        if (answer) return answer(f.mosi);
        if (replies.empty()) return 0xFF;
        const std::uint8_t r = replies.front();
        replies.pop_front();
        return r;
    }
};

// ---- LT: timing, selects and routing, with the CPU at kernel time. -------------------------

struct timing_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"}, dev1{"dev1"};
    std::unique_ptr<M::lt> spim;
    initiator cpu{"cpu"};
    std::uint32_t status19 = 99, status20 = 99, rx = 99, rx_undriven = 99;
    explicit timing_lt(sc_module_name n) : sc_module(n) {
        spim = std::make_unique<M::lt>("spim0", D::soc_spim0, manifest_identity(), frame, faults, T);
        spim->cs0(dev0.spi);
        spim->cs1(dev1.spi);
        cpu.socket.bind(spim->socket);
        dev0.replies = {0x3C};
        dev1.replies = {0x96};
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(CLKDIV, 0); // cycle 1: 16-clock transfers from edge 2
        wait(T);
        cpu.write(CTRL, EN | CS_ASSERT); // cycle 2: select 0 low at edge 3
        wait(T);
        cpu.write(TXDATA, 0xA5); // cycle 3: starts at edge 4, completes at edge 20
        wait_until(at_edge(19));
        status19 = cpu.read(STATUS);
        wait_until(at_edge(20));
        status20 = cpu.read(STATUS);
        wait(T);
        rx = cpu.read(RXDATA); // cycle 21
        wait(T);
        cpu.write(CTRL, EN | CS_ASSERT | CS_SEL); // cycle 22: select 1 instead, at edge 23
        wait(T);
        cpu.write(TXDATA, 0x5A); // cycle 23: to device 1, edges 24..40
        wait_until(at_edge(41));
        cpu.write(CTRL, EN); // cycle 41: no select from edge 42
        wait(T);
        cpu.write(TXDATA, 0x77); // cycle 42: nobody selected, edges 43..59
        wait_until(at_edge(60));
        rx_undriven = cpu.read(RXDATA);
    }
};

// ---- LT: a decoupled CPU runs ahead; the device answers at the start edge's time, recorded while
// the engine advances, and the completion edge samples that answer. -------------------------

struct ahead_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"}, other{"other"}; // `other` on cs1 is never selected
    std::unique_ptr<M::lt> spim;
    initiator cpu{"cpu"};
    std::uint32_t status = 99, rx = 99;
    explicit ahead_lt(sc_module_name n) : sc_module(n) {
        spim = std::make_unique<M::lt>("spim0", D::soc_spim0, manifest_identity(), frame, faults, T);
        spim->cs0(dev0.spi);
        spim->cs1(other.spi);
        cpu.socket.bind(spim->socket);
        dev0.replies = {0xC4};
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(CLKDIV, 0, T * 0.5);          // local t1.5: cycle 1
        cpu.write(CTRL, EN | CS_ASSERT, T * 1.5); // cycle 2
        cpu.write(TXDATA, 0x3E, T * 2.5);       // cycle 3: starts at edge 4
        status = cpu.read(STATUS, T * 19.5);    // cycle 20: kernel still at t1
        rx = cpu.read(RXDATA, T * 20.5);
    }
};

// ---- UT: a transfer completes within its store. --------------------------------------------

struct run_ut final : sc_module {
    sticky_fault_sink faults;
    probe dev0{"dev0"}, other{"other"}; // `other` on cs1 is never selected
    std::unique_ptr<M::ut> spim, idle;  // `idle` is never accessed
    initiator cpu{"cpu"};
    std::uint32_t status = 99, rx = 99, status_after_read = 99, ignored_status = 99;
    explicit run_ut(sc_module_name n) : sc_module(n) {
        spim = std::make_unique<M::ut>("spim0", D::soc_spim0, manifest_identity(), faults);
        idle = std::make_unique<M::ut>("idle", D::soc_spim0, manifest_identity(), faults);
        spim->cs0(dev0.spi);
        spim->cs1(other.spi);
        cpu.socket.bind(spim->socket);
        dev0.replies = {0x03};
        SC_THREAD(script);
    }
    void script() {
        spim->reset();
        cpu.write(TXDATA, 0x11); // SPIM-05: EN = 0, ignored
        ignored_status = cpu.read(STATUS);
        cpu.write(CTRL, EN | LSB | CS_ASSERT);
        cpu.write(TXDATA, 0x01); // wire order 0x80
        status = cpu.read(STATUS);
        rx = cpu.read(RXDATA); // the reply 0000_0011 in LSB-first order is 0xC0
        status_after_read = cpu.read(STATUS);
        cpu.write(CTRL, EN);
    }
};

// ---- Cross-rung equivalence: one script, every mode and bit order, at UT and at LT. --------

std::uint8_t invert(std::uint8_t m) { return std::uint8_t(~m); }

struct script_result {
    std::vector<std::uint32_t> rx;
    std::vector<std::uint32_t> status;
};


void equivalence_script(initiator& cpu, script_result& out, bool poll) {
    const std::uint32_t bytes[] = {0x00, 0x01, 0x5A, 0x80, 0xC3, 0xFF, 0x12, 0x7E};
    unsigned i = 0;
    for (std::uint32_t mode = 0; mode < 4; ++mode)
        for (std::uint32_t lsb = 0; lsb < 2; ++lsb) {
            cpu.write(CTRL, EN | (mode << 1) | (lsb ? LSB : 0) | CS_ASSERT);
            if (poll) wait(T);
            cpu.write(TXDATA, bytes[i++ % 8]);
            if (poll) {
                wait(T);
                while (cpu.read(STATUS) & BUSY) wait(T);
                wait(T);
            }
            out.status.push_back(cpu.read(STATUS));
            if (poll) wait(T);
            out.rx.push_back(cpu.read(RXDATA));
            if (poll) wait(T);
        }
}

struct equiv final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe lt_dev{"lt_dev"}, ut_dev{"ut_dev"};
    probe lt_other{"lt_other"}, ut_other{"ut_other"}; // on cs1, never selected
    std::unique_ptr<M::lt> lt_spim;
    std::unique_ptr<M::ut> ut_spim;
    initiator lt_cpu{"lt_cpu"}, ut_cpu{"ut_cpu"};
    script_result lt_out, ut_out;
    explicit equiv(sc_module_name n) : sc_module(n) {
        lt_spim = std::make_unique<M::lt>("lt_spim", D::soc_spim0, manifest_identity(), frame,
                                          faults, T);
        ut_spim = std::make_unique<M::ut>("ut_spim", D::soc_spim0, manifest_identity(), faults);
        lt_spim->cs0(lt_dev.spi);
        ut_spim->cs0(ut_dev.spi);
        lt_spim->cs1(lt_other.spi);
        ut_spim->cs1(ut_other.spi);
        lt_dev.answer = ut_dev.answer = invert;
        lt_cpu.socket.bind(lt_spim->socket);
        ut_cpu.socket.bind(ut_spim->socket);
        SC_THREAD(lt_script);
        SC_THREAD(ut_script);
    }
    void lt_script() {
        wait_until(at_edge(1));
        equivalence_script(lt_cpu, lt_out, true);
    }
    void ut_script() {
        ut_spim->reset();
        equivalence_script(ut_cpu, ut_out, false);
    }
};

// ---- Parameters: unsupported values are refused at end of elaboration. ---------------------

struct params_bench final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> spim;
    std::unique_ptr<M::ut> spim_ut;
    explicit params_bench(sc_module_name n) : sc_module(n) {
        spim = std::make_unique<M::lt>("spim0", D::soc_spim0, manifest_identity(), frame, faults, T);
        spim_ut = std::make_unique<M::ut>("spim1", D::soc_spim0, manifest_identity(), faults);
    }
};

bool only_refusal(const view_base& v, const char* param) {
    return v.refusals().size() == 1 && v.refusals().front().find(param) != std::string::npos;
}

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
    broker.set_preset_cci_value("bad.spim0.chip_selects", cci::cci_value(3u));
    broker.set_preset_cci_value("bad.spim1.clkdiv_reset", cci::cci_value(4u));

    timing_lt timing("timing");
    ahead_lt ahead("ahead");
    run_ut ut("ut");
    equiv eq("eq");
    params_bench bad("bad");
    sc_start(at_edge(2000));

    add_case("SPIM-02, SPIM-04, SPIM-06, E6, R2: selects and transfers reach the selected device "
             "at their edge, with the clock period and CLKDIV + 1 clocks per half period; BUSY "
             "lasts 16 x (CLKDIV + 1) clocks (LT)", [&] {
        using sel = std::vector<std::pair<sc_time, bool>>;
        CHECK(timing.dev0.selects == (sel{{SC_ZERO_TIME, false}, {at_edge(3), true},
                                          {at_edge(23), false}}));
        CHECK(timing.dev1.selects == (sel{{SC_ZERO_TIME, false}, {at_edge(23), true},
                                          {at_edge(42), false}}));
        CHECK_EQ(timing.dev0.frames.size(), 1u);
        CHECK_EQ(timing.dev1.frames.size(), 1u);
        if (timing.dev0.frames.size() == 1 && timing.dev1.frames.size() == 1) {
            const auto& f0 = timing.dev0.frames[0];
            CHECK(f0.at == at_edge(4));
            CHECK_EQ(f0.mosi, std::uint8_t(0xA5));
            CHECK(!f0.cpol && !f0.cpha);
            CHECK(f0.duration == T * 16.0);
            CHECK(f0.clock == T); // the clock timing a clocked device places its pins with
            CHECK_EQ(f0.half, 1u); // CLKDIV = 0
            CHECK(timing.dev1.frames[0].at == at_edge(24));
            CHECK_EQ(timing.dev1.frames[0].mosi, std::uint8_t(0x5A));
        }
        CHECK_EQ(timing.status19, BUSY);
        CHECK_EQ(timing.status20, RX_VALID);
        CHECK_EQ(timing.rx, 0x3Cu);
        CHECK_EQ(timing.rx_undriven, 0u); // nobody selected: the undriven MISO samples 0
        CHECK(timing.faults.empty());
        const auto st = stats_of(*timing.spim);
        CHECK(has(st, "\"ip\":\"spi_master\""));
        CHECK(has(st, "\"rung\":\"lt\""));
        CHECK(has(st, "\"transfers\":3,\"completed\":3,\"busy_cycles\":48,"));
        CHECK(has(st, "\"undriven_transfers\":1}"));
        CHECK(fired(*timing.spim, "LT-SPI-BYTE-REPLY"));
    });
    add_case("SPIM-04, SPIM-07, E6: a decoupled CPU's select and transfer reach the device at their "
             "edges; the reply recorded while its access advances the engine is the byte the "
             "completion edge loads (LT)", [&] {
        using sel = std::vector<std::pair<sc_time, bool>>;
        CHECK(ahead.dev0.selects == (sel{{SC_ZERO_TIME, false}, {at_edge(3), true}}));
        CHECK_EQ(ahead.dev0.frames.size(), 1u);
        if (!ahead.dev0.frames.empty()) CHECK(ahead.dev0.frames[0].at == at_edge(4));
        CHECK_EQ(ahead.status, RX_VALID);
        CHECK_EQ(ahead.rx, 0xC4u);
        CHECK(ahead.other.frames.empty());
        CHECK(ahead.faults.empty());
        CHECK(has(stats_of(*ahead.spim), "\"lt_input_skew\":0,"));
    });
    add_case("SPIM-01, SPIM-05, UT-TRANSFER-INSTANT: at UT a transfer completes within its store "
             "and BUSY is never observed", [&] {
        CHECK_EQ(ut.ignored_status, 0u);
        CHECK_EQ(ut.status, RX_VALID);
        CHECK_EQ(ut.rx, 0xC0u);
        CHECK_EQ(ut.status_after_read, 0u);
        CHECK_EQ(ut.dev0.frames.size(), 1u);
        if (!ut.dev0.frames.empty()) {
            CHECK_EQ(ut.dev0.frames[0].mosi, std::uint8_t(0x80));
            CHECK(ut.dev0.frames[0].duration == SC_ZERO_TIME);
            CHECK(ut.dev0.frames[0].clock == SC_ZERO_TIME);
            CHECK_EQ(ut.dev0.frames[0].half, 4u); // CLKDIV at reset is 3
            CHECK(ut.dev0.frames[0].at == SC_ZERO_TIME);
        }
        CHECK(ut.other.frames.empty());
        CHECK(fired(*ut.spim, "UT-TRANSFER-INSTANT"));
        CHECK(ut.faults.empty());
    });
    add_case("C3, C9: UT has no clock, so busy_cycles prints \"n/a (UT)\", before and after a "
             "transfer; event counts stay numeric", [&] {
        const auto st = stats_of(*ut.spim);
        CHECK(has(st, "\"rung\":\"ut\""));
        CHECK(has(st, "\"transfers\":1,\"completed\":1,\"busy_cycles\":\"n/a (UT)\","
                      "\"tx_ignored_disabled\":1,"));
        const auto idle = stats_of(*ut.idle);
        CHECK(has(idle, "\"rung\":\"ut\""));
        CHECK(has(idle, "\"transfers\":0,\"completed\":0,\"busy_cycles\":\"n/a (UT)\","));
        for (const auto* s : {&st, &idle}) CHECK(s->find("\"busy_cycles\":0") == std::string::npos);
    });
    add_case("Contract 3 cross-rung equivalence: every mode and bit order gives the same bytes, "
             "frames and status at UT and LT", [&] {
        CHECK_EQ(eq.lt_out.rx.size(), 8u);
        CHECK(eq.lt_out.rx == eq.ut_out.rx);
        CHECK(eq.lt_out.status == eq.ut_out.status);
        // The device inverts MISO, so RXDATA is the complement of TXDATA in every order.
        const std::uint32_t bytes[] = {0x00, 0x01, 0x5A, 0x80, 0xC3, 0xFF, 0x12, 0x7E};
        for (std::size_t i = 0; i < eq.lt_out.rx.size(); ++i) {
            CHECK_EQ(eq.lt_out.rx[i], (~bytes[i]) & 0xFFu);
            CHECK_EQ(eq.lt_out.status[i], RX_VALID);
        }
        CHECK_EQ(eq.lt_dev.frames.size(), eq.ut_dev.frames.size());
        for (std::size_t i = 0; i < eq.lt_dev.frames.size() && i < eq.ut_dev.frames.size(); ++i) {
            const auto &a = eq.lt_dev.frames[i], &b = eq.ut_dev.frames[i];
            CHECK(a.mosi == b.mosi && a.cpol == b.cpol && a.cpha == b.cpha && a.half == b.half);
            CHECK(a.clock == T && b.clock == SC_ZERO_TIME);
            CHECK_EQ(a.cpol, bool(i / 2 & 2)); // mode = i / 2; CPOL is bit 1 of the mode
            CHECK_EQ(a.cpha, bool(i / 2 & 1));
        }
        CHECK(eq.lt_other.frames.empty());
        CHECK(eq.ut_other.frames.empty());
        CHECK(eq.faults.empty());
    });
    add_case("C5: unsupported chip_selects and clkdiv_reset are refused; defaults are not", [&] {
        CHECK(only_refusal(*bad.spim, "chip_selects"));
        CHECK(only_refusal(*bad.spim_ut, "clkdiv_reset"));
        for (const view_base* v : {static_cast<const view_base*>(timing.spim.get()),
                                   static_cast<const view_base*>(ut.spim.get()),
                                   static_cast<const view_base*>(eq.lt_spim.get())})
            CHECK(v->refusals().empty());
        CHECK_EQ(timing.spim->spim_params.clkdiv_reset.get_value(), 3u);
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
