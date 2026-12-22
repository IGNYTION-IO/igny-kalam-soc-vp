// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-11-14
// Description : GPIO functional core with the shared edge engine.
// =============================================================================
// GPIO functional core and the shared edge engine, without SystemC.
// Expected values are typed by hand from Spec v1.2.1 (section 7 GPIO table, GPIO-01, GPIO-02,
// TOP-03, RST-01, RST-03, section 3, MAP-03, MAP-06, KSB-04) and Kalam IP contract 3.
#include "../common/check.hpp"

#include <kalam/ip/engine.hpp>
#include <kalam/ip/gpio/gpio_core.hpp>
#include <kalam/regs/generated/banks.hpp>
#include <kalam/regs/generated/ids.hpp>

#include <cstring>
#include <stdexcept>

using namespace kalam::ip;
namespace R = kalam::regs;
namespace G = kalam::regs::gpio;
namespace D = kalam::regs::generated;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr std::uint64_t P = 10; // ticks per clock: edge k is at time 10k

constexpr std::uint32_t OUT = 0x00, OE = 0x04, IN = 0x08, OUT_SET = 0x0C, OUT_CLR = 0x10,
                        OUT_TGL = 0x14;

struct observer final : engine_observer {
    std::vector<output_record> records;
    std::vector<std::string> infos, errors;
    void deliver(const output_record& r) override { records.push_back(r); }
    void diagnostic(severity s, const char* code, const std::string&) override {
        (s == severity::info ? infos : errors).emplace_back(code);
    }
    std::size_t infos_of(const char* code) const {
        std::size_t n = 0;
        for (const auto& i : infos) n += i == code;
        return n;
    }
};

// Reset asserted in cycle 0 only: edge 1 is the reset edge, cycle 1 onwards runs.
scripted_control standard_frame() {
    scripted_control f(RST);
    f.set_from(1, RUN);
    return f;
}

struct rig {
    scripted_control frame;
    sticky_fault_sink faults;
    observer obs;
    gpio::core core{D::soc_gpio0};
    engine e;
    explicit rig(scripted_control f = standard_frame())
        : frame(std::move(f)), e("soc.gpio0", core, frame, faults, obs, P) {
        e.power_on();
    }
    access_result w(std::uint32_t off, std::uint32_t v, std::uint64_t c) {
        return e.access(R::op::write, off, 4, 0xF, v, c);
    }
    access_result r(std::uint32_t off, std::uint64_t c) {
        return e.access(R::op::read, off, 4, 0xF, 0, c);
    }
    std::uint32_t read_ok(std::uint32_t off, std::uint64_t c) {
        const auto a = r(off, c);
        CHECK(a.outcome == access_outcome::ok);
        return a.rdata;
    }
    // Device-visible records on one port after the pre-reset ones.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> port(std::uint32_t p) const {
        std::vector<std::pair<std::uint64_t, std::uint32_t>> v;
        for (const auto& r : obs.records)
            if (r.port == p && r.edge > 0) v.emplace_back(r.edge, r.value);
        return v;
    }
};

using seq = std::vector<std::pair<std::uint64_t, std::uint32_t>>;

// Null-safe views of results, so a mutant fails a check instead of crashing the test.
std::string code(const access_result& r) { return r.code ? r.code : ""; }
std::string first_code(const sticky_fault_sink& f) { return f.first() ? f.first()->code : ""; }
bool first_is(const sticky_fault_sink& f, fault_kind k) { return f.first() && f.first()->kind == k; }

} // namespace

// ---- T1 reset ------------------------------------------------------------------------------

TEST_CASE("T1 reset values, GPIO-02 IN is 0 for two cycles after reset") {
    rig g;
    g.e.record_input(gpio::in_port_gpio_i, 0, 0xA5); // driven before and through reset
    CHECK_EQ(g.read_ok(IN, 1), 0u);
    CHECK_EQ(g.read_ok(IN, 2), 0u);
    CHECK_EQ(g.read_ok(IN, 3), 0xA5u);
    CHECK_EQ(g.read_ok(OUT, 4), 0u);
    CHECK_EQ(g.read_ok(OE, 5), 0u);
    // R2: the reset-implied outputs are on the ports before the first reset; the reset edge
    // changes nothing, so it emits no record.
    CHECK(g.obs.records == (std::vector<output_record>{{0, gpio::out_port_gpio_o, 0, 0},
                                                       {0, gpio::out_port_gpio_oe, 0, 0}}));
    CHECK(g.faults.empty());
}

// ---- T2 access types -----------------------------------------------------------------------

TEST_CASE("T2 RW round trip, unused bits, RO write ignored, WO reads 0, MAP-06 holes") {
    rig g;
    CHECK(g.w(OUT, 0xFFFFFFFF, 1).outcome == access_outcome::ok);
    CHECK_EQ(g.read_ok(OUT, 2), 0xFFu); // unused bits read 0
    CHECK(g.w(OE, 0x5A, 3).outcome == access_outcome::ok);
    CHECK_EQ(g.read_ok(OE, 4), 0x5Au);
    CHECK(g.w(OUT, 0, 5).outcome == access_outcome::ok);
    CHECK_EQ(g.read_ok(OUT, 6), 0u);
    CHECK(g.w(OUT, 0x3C, 7).outcome == access_outcome::ok);
    // RO write: OK, ignored, no side effect on IN or on any other register (section 3).
    CHECK(g.w(IN, 0xC3, 8).outcome == access_outcome::ok);
    CHECK_EQ(g.read_ok(IN, 9), 0u);
    CHECK_EQ(g.read_ok(OUT, 10), 0x3Cu);
    CHECK_EQ(g.read_ok(OE, 11), 0x5Au);
    // WO registers read 0 (section 3).
    CHECK_EQ(g.read_ok(OUT_SET, 12), 0u);
    CHECK_EQ(g.read_ok(OUT_CLR, 13), 0u);
    CHECK_EQ(g.read_ok(OUT_TGL, 14), 0u);
    // Holes: OK, read 0, write ignored, hole information (MAP-06).
    const auto h1 = g.r(0x18, 15);
    CHECK(h1.outcome == access_outcome::hole);
    CHECK_EQ(h1.rdata, 0u);
    CHECK(g.w(0xFC, 0xFFFFFFFF, 16).outcome == access_outcome::hole);
    CHECK_EQ(g.read_ok(OUT, 17), 0x3Cu);
    CHECK_EQ(g.e.stats().holes, 2u);
    CHECK_EQ(g.obs.infos_of("hole"), 2u);
    CHECK(g.faults.empty());
    CHECK(g.obs.errors.empty());
}

// ---- T3 / T5 side effects and behaviour ----------------------------------------------------

TEST_CASE("T3 T5 OUT_SET, OUT_CLR, OUT_TGL, and records at the commit edge") {
    rig g;
    g.w(OUT, 0x0F, 1);
    g.w(OUT_SET, 0xF0, 2);
    CHECK_EQ(g.read_ok(OUT, 3), 0xFFu);
    g.w(OUT_CLR, 0x0F, 4);
    CHECK_EQ(g.read_ok(OUT, 5), 0xF0u);
    g.w(OUT_TGL, 0xFF, 6);
    CHECK_EQ(g.read_ok(OUT, 7), 0x0Fu);
    g.w(OUT_SET, 0x100, 8); // bit 8 is not a pin
    CHECK_EQ(g.read_ok(OUT, 9), 0x0Fu);
    g.w(OE, 0x81, 10);
    g.e.advance_to(11);
    CHECK(g.port(gpio::out_port_gpio_o) == (seq{{2, 0x0F}, {3, 0xFF}, {5, 0xF0}, {7, 0x0F}}));
    CHECK(g.port(gpio::out_port_gpio_oe) == (seq{{11, 0x81}}));
    for (const auto& r : g.obs.records) CHECK(r.edge == 0 ? r.epoch == 0 : r.epoch == 1);
    CHECK_EQ(g.e.stats().register_writes[G::OUT_SET], 2u);
    CHECK_EQ(g.e.stats().register_reads[G::OUT], 4u);
}

TEST_CASE("T5 GPIO-01 IN follows gpio_i two cycles after a change, regardless of OE") {
    for (const std::uint32_t oe : {0x00u, 0xFFu}) {
        rig g;
        g.w(OE, oe, 1);
        g.e.record_input(0, 20 * P + 5, 0x3C); // changes inside cycle 20
        CHECK_EQ(g.read_ok(IN, 20), 0u);
        CHECK_EQ(g.read_ok(IN, 21), 0u);
        CHECK_EQ(g.read_ok(IN, 22), 0x3Cu);
    }
}

TEST_CASE("T5 input bits above the pin width are not visible") {
    rig g;
    g.e.record_input(0, 5, 0xFFFFFF00u | 0x81u);
    CHECK_EQ(g.read_ok(IN, 3), 0x81u);
}

// ---- T4 undefined and contract -------------------------------------------------------------

TEST_CASE("T4 subword and partial enables are UNDEFINED (MAP-03), not contract") {
    rig g;
    const auto b = g.e.access(R::op::read, OUT, 1, 0x1, 0, 1);
    CHECK(b.outcome == access_outcome::undefined_subword);
    const auto h = g.e.access(R::op::write, OUT, 2, 0x3, 0xFF, 2);
    CHECK(h.outcome == access_outcome::undefined_subword);
    const auto p = g.e.access(R::op::write, OUT, 4, 0x7, 0xFF, 3);
    CHECK(p.outcome == access_outcome::undefined_subword);
    CHECK_EQ(g.read_ok(OUT, 4), 0u); // no state change
    CHECK_EQ(g.e.stats().undefined_accesses, 3u);
    CHECK(g.faults.empty());
}

TEST_CASE("T4 malformed accesses and a second access in a cycle are initiator-contract") {
    rig g;
    const auto m = g.r(2, 1); // misaligned word
    CHECK(m.outcome == access_outcome::initiator_contract);
    CHECK(code(m) == "malformed-access");
    CHECK(g.r(0x100, 2).outcome == access_outcome::initiator_contract); // outside the window
    CHECK(g.e.access(R::op::read, 0, 3, 0x7, 0, 3).outcome == access_outcome::initiator_contract);
    CHECK(g.w(OUT, 1, 4).outcome == access_outcome::ok);
    const auto twice = g.w(OUT, 2, 4);
    CHECK(twice.outcome == access_outcome::initiator_contract);
    CHECK(code(twice) == "second-access-in-cycle");
    CHECK_EQ(g.read_ok(OUT, 5), 1u); // only the first access committed
    CHECK_EQ(g.faults.count(), 4u);
    CHECK(first_is(g.faults, fault_kind::initiator_contract));
    CHECK_EQ(g.e.stats().contract_errors, 4u);
}

TEST_CASE("T4 debug reads have no side effect; peripheral debug writes are refused") {
    rig g;
    CHECK(!g.e.debug_read(OUT, 4, 0xF, 0).transferred); // before reset: nothing defined
    g.w(OUT, 0x42, 1);
    g.e.advance_to(3);
    const auto d = g.e.debug_read(OUT, 4, 0xF, 3);
    CHECK(d.transferred);
    CHECK_EQ(d.value, 0x42u);
    CHECK(g.e.debug_read(IN, 4, 0xF, 3).transferred);
    CHECK(!g.e.debug_read(OUT_SET, 4, 0xF, 3).transferred); // WO: 0 bytes
    CHECK(!g.e.debug_read(0x18, 4, 0xF, 3).transferred);    // hole: 0 bytes
    CHECK(!g.e.debug_read(OUT, 1, 0x1, 3).transferred);     // subword: 0 bytes
    // Debug reads never affect statistics (C1.6).
    CHECK_EQ(g.e.stats().reads, 0u);
    CHECK_EQ(g.e.stats().register_reads[0] + g.e.stats().register_reads[2], 0u);
    CHECK_EQ(g.e.stats().holes + g.e.stats().undefined_accesses, 0u);
    CHECK(g.faults.empty());
    // A peripheral refuses every debug write as such, whatever its payload (R2, R5).
    CHECK(!g.e.accepts_debug_write());
    CHECK(!g.e.debug_write(OUT, 4, 0xF, 0x55, 3));
    CHECK_EQ(g.faults.count(), 1u);
    CHECK(first_is(g.faults, fault_kind::initiator_contract));
    if (g.faults.first()) CHECK_EQ(g.faults.first()->code, std::string("peripheral-debug-write"));
    CHECK_EQ(g.e.debug_read(OUT, 4, 0xF, 3).value, 0x42u);
    g.e.debug_write_refused(3);
    CHECK_EQ(g.faults.count(), 2u);
}

// ---- T10 edge order at the engine level ----------------------------------------------------

TEST_CASE("T10 advance(n) equals n single edges across synchroniser transitions") {
    for (const std::uint64_t n : {1u, 2u, 3u, 7u}) {
        gpio::core a{D::soc_gpio0}, b{D::soc_gpio0};
        struct null_sink final : output_sink {
            void emit(std::uint32_t, std::uint32_t) override {}
        } sink;
        std::uint32_t x = 0x0F;
        for (auto* c : {&a, &b}) {
            c->step(edge_input{1, RST, &x, 1, nullptr, nullptr}, sink);
            x = 0x0F;
            c->step(edge_input{2, RUN, &x, 1, nullptr, nullptr}, sink);
            x = 0xF0;
            c->step(edge_input{3, RUN, &x, 1, nullptr, nullptr}, sink); // sync1 F0, sync2 0F
        }
        CHECK_EQ(a.sync1(), 0xF0u);
        CHECK_EQ(a.sync2(), 0x0Fu);
        x = 0x33;
        for (std::uint64_t i = 0; i < n; ++i)
            a.step(edge_input{4 + i, RUN, &x, 1, nullptr, nullptr}, sink);
        b.advance_idle(n, RUN, &x);
        CHECK_EQ(b.sync1(), a.sync1());
        CHECK_EQ(b.sync2(), a.sync2());
    }
}

TEST_CASE("T10 long idle across several input changes equals edge-by-edge stepping") {
    rig batched, stepped;
    for (auto* g : {&batched, &stepped}) {
        g->e.record_input(0, 5, 0x11);
        g->e.record_input(0, 50 * P + 5, 0x22);
        g->e.record_input(0, 51 * P + 5, 0x44);
        g->e.record_input(0, 80 * P, 0x88); // exactly at edge 80: first sampled at edge 81
    }
    for (std::uint64_t k = 1; k <= 99; ++k) stepped.e.advance_to(k);
    CHECK_EQ(batched.read_ok(IN, 52), 0x22u);
    CHECK_EQ(stepped.e.applied(), 99u);
    CHECK_EQ(stepped.read_ok(IN, 99), 0x88u);
    CHECK_EQ(batched.read_ok(IN, 82), 0x88u);
    rig late;
    late.e.record_input(0, 50 * P + 5, 0x22);
    late.e.record_input(0, 51 * P + 5, 0x44);
    CHECK_EQ(late.read_ok(IN, 53), 0x44u);
    CHECK_EQ(late.e.stats().input_skew, 0u);
}

TEST_CASE("T10 Trace D: pending write plus synchroniser update at the same edge, both orders") {
    for (const bool clock_first : {true, false}) {
        for (const std::uint32_t reg : {IN, OUT}) {
            rig g;
            const std::uint64_t c = 10;
            g.e.record_input(0, (c - 1) * P + 5, 0x01); // sync1 at edge c, sync2 at edge c+1
            g.w(OUT_TGL, 0x01, c);
            if (clock_first) g.e.advance_to(c + 1);
            CHECK_EQ(g.read_ok(reg, c + 1), 0x01u);
        }
    }
}

TEST_CASE("T10 Trace E: same-edge read after write, both orders") {
    for (const bool clock_first : {true, false}) {
        rig g;
        g.w(OUT, 0x5A, 4);
        if (clock_first) g.e.advance_to(5);
        CHECK_EQ(g.read_ok(OUT, 5), 0x5Au);
    }
}

// ---- T11 reset lifecycle -------------------------------------------------------------------

namespace {
constexpr std::uint64_t K = 10;
// Trace G timing: ctrl(K) still running, ctrl(K+1..K+3) in reset, released from K+4. Reset is
// applied at edges K+2, K+3 and K+4.
scripted_control trace_g_frame(ctrl_state during = RST) {
    scripted_control f(RST);
    f.set_from(1, RUN);
    f.set_from(K + 1, during);
    f.set_from(K + 4, RUN);
    return f;
}
} // namespace

TEST_CASE("T11 R8 a: normal access before the first reset edge is initiator-contract") {
    scripted_control f(RUN);
    f.set_from(3, RST);
    f.set_from(4, RUN);
    rig g(std::move(f));
    const auto a = g.w(OUT, 0xFF, 1);
    CHECK(a.outcome == access_outcome::initiator_contract);
    CHECK(code(a) == "access-before-reset");
    CHECK_EQ(g.e.stats().writes, 0u);
    CHECK_EQ(g.read_ok(OUT, 5), 0u);
    CHECK_EQ(g.faults.count(), 1u);
}

TEST_CASE("T11 R8' c / Trace G: commits around a reset arrival; case (b) cancelled, no fault") {
    rig g(trace_g_frame());
    CHECK(g.w(OUT, 1, K - 1).outcome == access_outcome::ok);     // (c): commits at K
    CHECK(g.w(OUT_TGL, 1, K).outcome == access_outcome::ok);     // (c): commits at K+1
    CHECK(g.e.classify(K + 1) == admission::first_reset_cycle);
    CHECK(g.w(OUT, 1, K + 1).outcome == access_outcome::ok);     // (b): admitted
    CHECK_EQ(g.read_ok(OUT, K + 4), 0u);
    CHECK(g.port(gpio::out_port_gpio_o) == (seq{{K, 1}, {K + 1, 0}}));
    for (const auto& r : g.obs.records)
        if (r.edge > 0) CHECK_EQ(r.epoch, 1u);
    CHECK_EQ(g.e.epoch(), 4u); // reset edges K+2, K+3, K+4
    CHECK_EQ(g.e.stats().reset_cancels, 1u);
    CHECK_EQ(g.obs.infos_of("reset-cancel"), 1u);
    CHECK(g.faults.empty());
    CHECK(g.obs.errors.empty());
}

TEST_CASE("T11 R8' b / Trace H: access while reset is applied and still asserted") {
    rig g(trace_g_frame());
    g.w(OUT, 0x0F, K - 1);
    const auto a = g.w(OUT, 0xFF, K + 2);
    CHECK(a.outcome == access_outcome::initiator_contract);
    CHECK(code(a) == "access-during-reset");
    CHECK_EQ(g.faults.count(), 1u);
    CHECK(first_is(g.faults, fault_kind::initiator_contract));
    CHECK_EQ(g.read_ok(OUT, K + 5), 0u);
}

TEST_CASE("T11 R8' b / Trace H for boot_hold, and R8 f: hold is not a reset of the IP") {
    rig g(trace_g_frame(HOLD));
    g.w(OE, 0x0F, K - 1);
    CHECK(g.e.classify(K + 1) == admission::first_hold_cycle);
    CHECK(g.w(OUT, 0x03, K + 1).outcome == access_outcome::ok); // (b'): committed normally
    const auto a = g.w(OUT, 0xFF, K + 2);
    CHECK(a.outcome == access_outcome::initiator_contract);
    CHECK(code(a) == "access-during-boot-hold");
    CHECK_EQ(g.read_ok(OUT, K + 5), 0x03u);
    CHECK_EQ(g.read_ok(OE, K + 6), 0x0Fu);
    CHECK_EQ(g.e.epoch(), 1u);
    CHECK_EQ(g.e.stats().reset_cancels, 0u);
    CHECK_EQ(g.faults.count(), 1u);
}

TEST_CASE("T11 K2 order: reset arriving during an applied boot_hold is still case (a)") {
    // Reset and hold in cycle 0; reset released in cycles 1-2 with hold kept; reset asserted again
    // in cycle 3. The core was already held, so (a) matches before (b) (KSB-04, RST-02).
    constexpr ctrl_state RST_HOLD{false, true, false};
    scripted_control f(RST_HOLD);
    f.set_from(1, HOLD);
    f.set_from(3, RST_HOLD);
    f.set_from(5, RUN);
    f.constant_through(20);
    rig g(std::move(f));
    g.e.advance_to(2);
    CHECK(g.e.classify(2) == admission::refused_hold);
    CHECK(g.e.classify(3) == admission::refused_hold);
    const auto a = g.w(OUT, 0xFF, 3);
    CHECK(a.outcome == access_outcome::initiator_contract);
    CHECK(code(a) == "access-during-boot-hold");
    CHECK_EQ(g.e.stats().writes, 0u);
    CHECK_EQ(g.e.stats().reset_cancels, 0u);
    CHECK_EQ(g.read_ok(OUT, 7), 0u);
    CHECK_EQ(g.faults.count(), 1u);
}

TEST_CASE("T11 K2 order: reset and hold asserting in the same cycle is case (b)") {
    // Neither was applied before cycle c, so (a) does not match and the first reset cycle wins.
    constexpr ctrl_state RST_HOLD{false, true, false};
    scripted_control f(RST);
    f.set_from(1, RUN);
    f.set_from(4, RST_HOLD);
    f.set_from(6, RUN);
    f.constant_through(20);
    rig g(std::move(f));
    g.e.advance_to(4);
    CHECK(g.e.classify(4) == admission::first_reset_cycle);
    CHECK(g.w(OUT, 0xFF, 4).outcome == access_outcome::ok);
    CHECK_EQ(g.read_ok(OUT, 8), 0u);
    CHECK_EQ(g.e.stats().reset_cancels, 1u);
    CHECK(g.faults.empty());
}

TEST_CASE("T11 R8 e: a synchroniser transition due at a reset edge is not applied (GPIO-02)") {
    rig g(trace_g_frame());
    g.e.record_input(0, K * P + 5, 0xFF); // sync1 at edge K+1, would reach sync2 at K+2
    g.e.advance_to(K + 1);
    CHECK_EQ(g.core.sync1(), 0xFFu);
    g.e.advance_to(K + 2);
    CHECK_EQ(g.core.sync1(), 0u);
    CHECK_EQ(g.core.sync2(), 0u);
    CHECK_EQ(g.read_ok(IN, K + 4), 0u);
    CHECK_EQ(g.read_ok(IN, K + 5), 0u);
    CHECK_EQ(g.read_ok(IN, K + 6), 0xFFu);
}

TEST_CASE("T11 reset with no later access still emits its output record") {
    rig g(trace_g_frame());
    g.w(OUT, 1, K - 1);
    const auto d = g.e.next_deadline();
    CHECK(d && *d == K);
    g.e.advance_to(K);
    const auto boundary = g.e.next_deadline();
    CHECK(boundary && *boundary == K + 2); // the first reset edge
    g.e.advance_to(K + 2);
    CHECK(g.port(gpio::out_port_gpio_o) == (seq{{K, 1}, {K + 2, 0}}));
}

TEST_CASE("T11 R8' i: stale-epoch plan and receipt are model faults and are not applied") {
    for (const bool is_write : {true, false}) {
        rig g(trace_g_frame());
        g.e.advance_to(K + 5); // epoch 4
        engine::pending p;
        p.is_write = is_write;
        if (is_write) p.plan = g.core.registers().plan_write(G::OUT, 0x55, 3, K + 7);
        else p.receipt = R::read_receipt{G::OUT, 3, K + 7, 0};
        p.edge = K + 7;
        p.epoch = 3;
        p.admitted_cycle = K + 6;
        p.admitted_prev = RUN;
        p.admitted_now = RUN;
        g.e.inject_pending_for_test(p);
        CHECK(g.e.advance_to(K + 8));
        CHECK_EQ(g.faults.count(), 1u);
        CHECK(first_is(g.faults, fault_kind::model_fault));
        CHECK(first_code(g.faults) == "stale-epoch");
        CHECK_EQ(g.read_ok(OUT, K + 8), 0u);
        CHECK_EQ(g.e.stats().model_faults, 1u);
    }
}

TEST_CASE("T11 R8' j: a plan admitted under a different control frame is a model fault") {
    rig g;
    g.e.advance_to(5);
    engine::pending p;
    p.is_write = true;
    p.plan = g.core.registers().plan_write(G::OUT, 0x55, g.e.epoch(), 7);
    p.edge = 7;
    p.epoch = g.e.epoch();
    p.admitted_cycle = 6;
    p.admitted_prev = RUN;
    p.admitted_now = HOLD; // the published frame says RUN
    g.e.inject_pending_for_test(p);
    g.e.advance_to(7);
    CHECK_EQ(g.faults.count(), 1u);
    CHECK(first_code(g.faults) == "control-mismatch");
    CHECK_EQ(g.read_ok(OUT, 8), 0u);
}

TEST_CASE("T11 K5: an unpublished control frame and an access in the applied past are faults") {
    scripted_control f(RST, 5);
    f.set_from(1, RUN);
    rig g(std::move(f));
    const auto a = g.w(OUT, 1, 9);
    CHECK(a.outcome == access_outcome::model_fault);
    CHECK(first_code(g.faults) == "control-unpublished");
    CHECK(!g.faults.empty());
    rig h;
    h.e.advance_to(6);
    CHECK(h.w(OUT, 1, 4).outcome == access_outcome::model_fault);
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
