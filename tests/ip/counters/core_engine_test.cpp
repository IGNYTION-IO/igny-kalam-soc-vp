// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-11-14
// Description : Counters functional core with the shared edge engine.
// =============================================================================
// Counters functional core and the shared edge engine, without SystemC.
// Expected values are typed by hand from Spec v1.1 (section 7 counters table, CNT-01..CNT-06,
// CORE-11, CORE-13, RST-01, RST-02, section 3, MAP-03, MAP-06) and Kalam IP contract 3
// (K2 admission, R8 d and h, Trace G').
//
// Timeline used throughout: ctrl(0) asserts reset, so edge 1 is the reset edge. From cycle 1 on,
// every running edge k counts ctrl(k-1); a value read in cycle c is the value after edge c, which
// is c - 1 when every cycle since cycle 1 has been running.
#include "../common/check.hpp"

#include <kalam/ip/counters/counters_core.hpp>
#include <kalam/ip/engine.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <string>
#include <vector>

using namespace kalam::ip;
namespace R = kalam::regs;
namespace D = kalam::regs::generated;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RET{true, false, true}; // running; the closing instruction retires
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr ctrl_state HOLD_RET{true, true, true}; // a retirement under boot_hold: hold wins
constexpr std::uint64_t P = 10;
constexpr std::uint64_t TWO32 = std::uint64_t{1} << 32;

constexpr std::uint32_t CYCLE_LO = 0x00, CYCLE_HI = 0x04, INSTRET_LO = 0x08, INSTRET_HI = 0x0C;

struct observer final : engine_observer {
    std::vector<output_record> records;
    std::vector<std::string> infos, errors;
    void deliver(const output_record& r) override { records.push_back(r); }
    void diagnostic(severity s, const char* code, const std::string&) override {
        (s == severity::info ? infos : errors).emplace_back(code);
    }
    std::size_t count(const std::vector<std::string>& v, const char* code) const {
        std::size_t n = 0;
        for (const auto& i : v) n += i == code;
        return n;
    }
};

// ctrl(0) = reset, then each (cycle, state) change in order.
scripted_control frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST);
    for (const auto& [c, s] : changes) f.set_from(c, s);
    return f;
}

struct rig {
    scripted_control frame;
    sticky_fault_sink faults;
    observer obs;
    counters::core core;
    engine e;
    explicit rig(scripted_control f,
                 counters::cycle_source s = counters::cycle_source::every_clock)
        : frame(std::move(f)), core(D::soc_cnt0, s), e("soc.cnt0", core, frame, faults, obs, P) {
        e.power_on();
    }
    access_result r(std::uint32_t off, std::uint64_t c) {
        return e.access(R::op::read, off, 4, 0xF, 0, c);
    }
    access_result w(std::uint32_t off, std::uint32_t v, std::uint64_t c) {
        return e.access(R::op::write, off, 4, 0xF, v, c);
    }
    std::uint32_t read_ok(std::uint32_t off, std::uint64_t c) {
        const auto a = r(off, c);
        CHECK(a.outcome == access_outcome::ok);
        return a.rdata;
    }
};

std::string q(const access_result& a) { return a.question ? a.question : ""; }

} // namespace

// ---- reset and counting ---------------------------------------------------------------------

TEST_CASE("T1 CNT-04: after reset both counters and both latched halves read 0") {
    rig t(frame({{1, RET}}));
    CHECK_EQ(t.read_ok(CYCLE_HI, 1), 0u); // HI before any LO since reset returns 0
    CHECK_EQ(t.read_ok(INSTRET_HI, 2), 0u);
    CHECK_EQ(t.read_ok(CYCLE_LO, 3), 2u); // counting from the first running clock
    CHECK_EQ(t.read_ok(INSTRET_LO, 4), 3u);
    CHECK(t.core.ready());
    CHECK(!t.faults.first());
    CHECK(t.obs.records.empty()); // the counters drive no output
}

TEST_CASE("T2 CNT-01, CNT-02, CORE-11, CORE-13: CYCLE counts every running clock, INSTRET only "
          "retirements, halted clocks included") {
    // Retirements close cycles 2, 3 and 5; from cycle 6 the core is halted (no retirement) but
    // still out of reset and boot_hold, so CYCLE keeps counting.
    rig t(frame({{1, RUN}, {2, RET}, {4, RUN}, {5, RET}, {6, RUN}}));
    CHECK_EQ(t.read_ok(INSTRET_LO, 10), 3u);
    CHECK_EQ(t.read_ok(CYCLE_LO, 11), 10u);
    CHECK_EQ(t.read_ok(INSTRET_LO, 20), 3u);
    CHECK_EQ(t.read_ok(CYCLE_LO, 21), 20u);
}

// ---- the latched high half -----------------------------------------------------------------

TEST_CASE("T3 CNT-06, CNT-03: LO returns the start-of-clock value and latches the high half of "
          "that same value, across low-half overflow") {
    rig t(frame({{1, RUN}}));
    // In cycle 2^32 the value is 0xFFFFFFFF; this clock's increment overflows the low half.
    CHECK_EQ(t.read_ok(CYCLE_LO, TWO32), 0xFFFFFFFFu);
    CHECK_EQ(t.read_ok(CYCLE_HI, TWO32 + 1), 0u); // the snapshot 0x0_FFFFFFFF, not 0x1_...
    CHECK_EQ(t.read_ok(CYCLE_LO, TWO32 + 2), 1u); // value 0x1_00000001
    CHECK_EQ(t.read_ok(CYCLE_HI, TWO32 + 3), 1u);
    CHECK_EQ(t.read_ok(INSTRET_HI, TWO32 + 4), 0u); // never retired
}

TEST_CASE("T3 CNT-03: each counter has its own latch") {
    rig t(frame({{1, RET}}));
    CHECK_EQ(t.read_ok(INSTRET_LO, TWO32), 0xFFFFFFFFu);
    CHECK_EQ(t.read_ok(INSTRET_HI, TWO32 + 1), 0u);
    CHECK_EQ(t.read_ok(INSTRET_LO, TWO32 + 2), 1u);
    CHECK_EQ(t.read_ok(INSTRET_HI, TWO32 + 3), 1u);
    // CYCLE has passed 2^32 too, but no CYCLE_LO read has latched it since reset.
    CHECK_EQ(t.read_ok(CYCLE_HI, TWO32 + 4), 0u);
    CHECK_EQ(t.read_ok(CYCLE_LO, TWO32 + 5), 4u);
    CHECK_EQ(t.read_ok(CYCLE_HI, TWO32 + 6), 1u);
}

TEST_CASE("T4 section 3: a write to a counter is ignored, succeeds, and never latches") {
    rig t(frame({{1, RUN}}));
    const auto a = t.w(CYCLE_LO, 0x1234, TWO32 + 5);
    CHECK(a.outcome == access_outcome::ok);
    CHECK(t.w(CYCLE_HI, 0xFFFF, TWO32 + 6).outcome == access_outcome::ok);
    CHECK(t.w(INSTRET_LO, 7, TWO32 + 7).outcome == access_outcome::ok);
    CHECK(t.w(INSTRET_HI, 7, TWO32 + 8).outcome == access_outcome::ok);
    CHECK_EQ(t.read_ok(CYCLE_HI, TWO32 + 9), 0u); // not latched by the write
    CHECK_EQ(t.read_ok(CYCLE_LO, TWO32 + 10), 9u); // value unchanged by the writes
    CHECK_EQ(t.read_ok(INSTRET_LO, TWO32 + 11), 0u);
    CHECK_EQ(t.e.stats().writes, 4u);
    CHECK(!t.faults.first());
}

TEST_CASE("T4 MAP-06 and MAP-03: a register-less offset reads 0; a byte access is undefined") {
    rig t(frame({{1, RUN}}));
    const auto h = t.r(0x10, 3);
    CHECK(h.outcome == access_outcome::hole);
    CHECK_EQ(h.rdata, 0u);
    CHECK(t.e.access(R::op::read, CYCLE_LO, 1, 0x1, 0, 4).outcome ==
          access_outcome::undefined_subword);
    CHECK_EQ(t.read_ok(CYCLE_HI, 5), 0u); // the undefined byte read latched nothing
}

TEST_CASE("T4 C1.6: a debug read of CYCLE_LO has no side effect") {
    rig t(frame({{1, RUN}}));
    const auto d = t.e.debug_read(CYCLE_LO, 4, 0xF, TWO32 + 5);
    CHECK(d.transferred);
    CHECK_EQ(d.value, 4u);
    CHECK_EQ(t.read_ok(CYCLE_HI, TWO32 + 6), 0u);
    CHECK_EQ(t.e.stats().reads, 1u);
}

// ---- reset and boot_hold -------------------------------------------------------------------

TEST_CASE("T11 R8 d / Trace G': a LO read cancelled by reset leaves both latches 0 (CNT-04)") {
    const std::uint64_t K = TWO32 + 10; // reset asserted from cycle K: edge K+1 is a reset edge
    rig t(frame({{1, RUN}, {K, RST}, {K + 1, RUN}}));
    CHECK_EQ(t.read_ok(CYCLE_LO, K - 2), 7u); // value 2^32 + 7: latches high half 1
    CHECK_EQ(t.read_ok(CYCLE_HI, K - 1), 1u);
    // Case (b): admitted in the first reset cycle, returns the start-of-clock value, and the
    // receipt is cancelled by the reset edge.
    CHECK_EQ(t.read_ok(CYCLE_LO, K), 9u);
    CHECK_EQ(t.read_ok(CYCLE_HI, K + 2), 0u);
    CHECK_EQ(t.read_ok(CYCLE_LO, K + 3), 2u);
    CHECK_EQ(t.e.stats().reset_cancels, 1u);
    CHECK_EQ(t.obs.count(t.obs.infos, "reset-cancel"), 1u);
    CHECK(!t.faults.first());
}

TEST_CASE("T11 R8 f, CNT-05, RST-02: boot_hold clears and stops both counters; counting starts on "
          "the first clock the core runs") {
    // Retirements close cycles 1..9; boot_hold applies at edges 11..13 (a retirement reported
    // under hold loses to the hold); the core runs again from cycle 13.
    rig t(frame({{1, RET}, {10, HOLD_RET}, {13, RUN}}));
    CHECK_EQ(t.read_ok(INSTRET_LO, 8), 7u);
    CHECK_EQ(t.read_ok(CYCLE_LO, 9), 8u);
    CHECK_EQ(t.read_ok(CYCLE_LO, 13), 0u);
    CHECK_EQ(t.read_ok(INSTRET_LO, 14), 0u);
    CHECK_EQ(t.read_ok(CYCLE_LO, 15), 2u);
    CHECK_EQ(t.e.stats().reset_edges, 1u); // boot_hold is not a reset
    CHECK(!t.faults.first());
}

TEST_CASE("T11 R8 h, CNT-05: HI after a boot_hold reload, before a new LO, is BLOCKED") {
    const std::uint64_t K = TWO32 + 20; // boot_hold during cycles K+1, K+2; runs from K+3
    rig t(frame({{1, RUN}, {K + 1, HOLD}, {K + 3, RUN}}));
    CHECK_EQ(t.read_ok(CYCLE_LO, TWO32 + 5), 4u); // latches high half 1
    const auto b = t.r(CYCLE_HI, K + 3);
    CHECK(b.outcome == access_outcome::blocked);
    CHECK_EQ(q(b), std::string("Q-CNT05"));
    CHECK_EQ(b.rdata, 0u);
    CHECK(!t.e.debug_read(CYCLE_HI, 4, 0xF, K + 3).transferred);
    CHECK(t.r(CYCLE_HI, K + 4).outcome == access_outcome::blocked); // no state change
    // INSTRET_HI was never latched since reset: 0 under either reading, so it is specified.
    CHECK_EQ(t.read_ok(INSTRET_HI, K + 5), 0u);
    // A fresh LO snapshot makes the following HI specified again.
    CHECK_EQ(t.read_ok(CYCLE_LO, K + 6), 3u);
    CHECK_EQ(t.read_ok(CYCLE_HI, K + 7), 0u);
    CHECK_EQ(t.e.stats().blocked_accesses, 2u);
    CHECK_EQ(t.obs.count(t.obs.errors, "blocked"), 2u);
    CHECK(!t.faults.first()); // blocked is not a fault
}

TEST_CASE("T11 R8 h, CNT-05: a half latched at the first boot_hold edge is conditional too") {
    const std::uint64_t K = TWO32 + 20;
    rig t(frame({{1, RUN}, {K + 1, HOLD}, {K + 4, RUN}}));
    // Case (b'): admitted in the first hold cycle; its latch lands on an edge where boot_hold
    // applies, which is exactly the unspecified case.
    CHECK_EQ(t.read_ok(INSTRET_LO, K + 1), 0u);
    const auto b = t.r(INSTRET_HI, K + 4);
    CHECK(b.outcome == access_outcome::blocked);
    CHECK_EQ(q(b), std::string("Q-CNT05"));
    CHECK_EQ(t.read_ok(CYCLE_HI, K + 5), 0u); // CYCLE was never latched
    CHECK(!t.faults.first());
}

TEST_CASE("T11 CNT-05 conditional half is cleared by rst_n: CNT-04 zeroes both latches") {
    const std::uint64_t K = TWO32 + 20;
    rig t(frame({{1, RUN}, {K + 1, HOLD}, {K + 3, RUN}, {K + 5, RST}, {K + 6, RUN}}));
    CHECK_EQ(t.read_ok(CYCLE_LO, TWO32 + 5), 4u);
    CHECK(t.r(CYCLE_HI, K + 3).outcome == access_outcome::blocked);
    CHECK_EQ(t.read_ok(CYCLE_HI, K + 7), 0u);
}

// ---- closed form and the UT source ---------------------------------------------------------

namespace {
struct null_sink final : output_sink {
    void emit(std::uint32_t, std::uint32_t) override {}
};
bool same(const counters::core::counter& a, const counters::core::counter& b) {
    return a.value == b.value && a.high_latch == b.high_latch && a.latched == b.latched &&
           a.conditional == b.conditional;
}
} // namespace

TEST_CASE("T10 advance_idle(n) equals n edges of step()") {
    null_sink sink;
    for (auto src : {counters::cycle_source::every_clock, counters::cycle_source::retired_only})
        for (const ctrl_state s : {RUN, RET, HOLD}) {
            counters::core a(D::soc_cnt0, src), b(D::soc_cnt0, src);
            for (auto* c : {&a, &b}) {
                c->step(edge_input{1, RST, nullptr, 0, nullptr, nullptr}, sink);
                for (std::uint64_t k = 2; k < 7; ++k)
                    c->step(edge_input{k, RET, nullptr, 0, nullptr, nullptr}, sink);
                const R::read_receipt rc{0, 1, 7, (std::uint64_t{5} << 32) | 3};
                c->step(edge_input{7, RET, nullptr, 0, nullptr, &rc}, sink);
            }
            a.advance_idle(37, s, nullptr);
            for (std::uint64_t k = 8; k < 8 + 37; ++k)
                b.step(edge_input{k, s, nullptr, 0, nullptr, nullptr}, sink);
            CHECK(same(a.cycle(), b.cycle()));
            CHECK(same(a.instret(), b.instret()));
        }
}

TEST_CASE("T10 UT source: CYCLE counts retired instructions only") {
    rig t(frame({{1, RUN}, {2, RET}, {4, RUN}, {5, RET}, {6, RUN}}),
          counters::cycle_source::retired_only);
    CHECK_EQ(t.read_ok(CYCLE_LO, 20), 3u);
    CHECK_EQ(t.read_ok(INSTRET_LO, 21), 3u);
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
