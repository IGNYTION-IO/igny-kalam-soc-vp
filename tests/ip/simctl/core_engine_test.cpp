// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-11-27
// Description : Simulation control functional core with the shared edge engine.
// =============================================================================
// Simulation control functional core and the shared edge engine, without SystemC.
// Expected values are typed by hand from Spec v1.2.1 (section 7 simulation control table, SIM-01,
// CORE-13, section 3, MAP-03, MAP-06, KSB-04, RST-02) and Kalam IP contract 3 (K2, R4).
#include "../common/check.hpp"

#include <kalam/ip/engine.hpp>
#include <kalam/ip/simctl/simctl_core.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <stdexcept>
#include <string>
#include <vector>

using namespace kalam::ip;
namespace R = kalam::regs;
namespace D = kalam::regs::generated;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr std::uint64_t P = 10; // ticks per clock: edge k is at time 10k

constexpr std::uint32_t PUTC = 0x00, EXIT = 0x04;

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

scripted_control frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST);
    for (const auto& [c, s] : changes) f.set_from(c, s);
    return f;
}

// Reset asserted in cycle 0 only: edge 1 is the reset edge, cycle 1 onwards runs.
scripted_control standard_frame() { return frame({{1, RUN}}); }

struct rig {
    scripted_control frame;
    sticky_fault_sink faults;
    observer obs;
    simctl::core core{D::soc_simctl0};
    engine e;
    explicit rig(scripted_control f = standard_frame())
        : frame(std::move(f)), e("soc.simctl0", core, frame, faults, obs, P) {
        e.power_on();
    }
    access_result w(std::uint32_t off, std::uint32_t v, std::uint64_t c, unsigned len = 4,
                    std::uint8_t en = 0xF) {
        return e.access(R::op::write, off, len, en, v, c);
    }
    access_result r(std::uint32_t off, std::uint64_t c) {
        return e.access(R::op::read, off, 4, 0xF, 0, c);
    }
    // (edge, value) of every record on one port.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> port(std::uint32_t p) const {
        std::vector<std::pair<std::uint64_t, std::uint32_t>> v;
        for (const auto& rec : obs.records)
            if (rec.port == p) v.emplace_back(rec.edge, rec.value);
        return v;
    }
};

using seq = std::vector<std::pair<std::uint64_t, std::uint32_t>>;

std::string code(const access_result& r) { return r.code ? r.code : ""; }

} // namespace

bool refused(const R::bank_desc& desc) {
    try {
        simctl::core c{desc};
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// The generated simctl bank with one register changed.
struct altered {
    R::reg_desc regs[2];
    R::bank_desc desc;
    explicit altered(void (*change)(R::reg_desc*)) : desc(D::soc_simctl0) {
        regs[0] = D::soc_simctl0.registers[0];
        regs[1] = D::soc_simctl0.registers[1];
        change(regs);
        desc.registers = regs;
    }
};

TEST_CASE("Construction: the section 7 simctl bank is accepted, any other bank refused") {
    CHECK(refused(D::soc_gpio0));
    R::bank_desc renamed = D::soc_simctl0;
    renamed.ip = "gpio";
    CHECK(refused(renamed));
    R::bank_desc short_bank = D::soc_simctl0;
    short_bank.count = 1;
    CHECK(refused(short_bank));
    CHECK(refused(altered([](R::reg_desc* r) { r[0].offset = 0x08; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[0].mode = R::access::rw; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[0].on_write = r[1].on_write; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[1].offset = 0x08; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[1].mode = R::access::rw; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[1].on_write = r[0].on_write; }).desc));
    CHECK(!refused(D::soc_simctl0));
    simctl::core right{D::soc_simctl0};
    CHECK(!right.ready());
    CHECK_EQ(right.input_count(), 0u);
}

TEST_CASE("SIM-01, CORE-13: a PUTC store is one character record at the edge that retires it") {
    rig g;
    CHECK(g.obs.records.empty()); // R2: no port carries a level, so power-on emits nothing
    CHECK(g.w(PUTC, 0x12345641, 3).outcome == access_outcome::ok); // 'A' in bits [7:0]
    CHECK(g.e.next_deadline() == std::optional<std::uint64_t>(4));
    CHECK(g.e.advance_to(3));
    CHECK(g.obs.records.empty()); // nothing before the store's own edge
    CHECK(g.e.advance_to(4));
    CHECK(g.obs.records ==
          (std::vector<output_record>{{4, simctl::out_port_putc, 0x41, g.e.epoch()}}));
    // Two equal characters are two events, each at its own edge.
    CHECK(g.w(PUTC, 'z', 5).outcome == access_outcome::ok);
    CHECK(g.w(PUTC, 'z', 6).outcome == access_outcome::ok);
    CHECK(g.w(PUTC, 0x100, 7).outcome == access_outcome::ok); // bits above [7:0] are not printed
    CHECK(g.e.advance_to(20));
    CHECK(g.port(simctl::out_port_putc) == (seq{{4, 0x41}, {6, 'z'}, {7, 'z'}, {8, 0x00}}));
    CHECK(g.port(simctl::out_port_exit).empty());
    CHECK_EQ(g.e.stats().writes, 4u);
    CHECK_EQ(g.e.stats().records, 4u);
    CHECK(g.faults.empty());
    CHECK(g.obs.errors.empty());
}

TEST_CASE("SIM-01, CORE-13: EXIT reports its full 32-bit code at its edge; 0 is pass") {
    rig g;
    CHECK(g.w(EXIT, 0, 3).outcome == access_outcome::ok);
    CHECK(g.e.advance_to(3));
    CHECK(g.obs.records.empty());
    CHECK(g.e.advance_to(4));
    CHECK(g.port(simctl::out_port_exit) == (seq{{4, 0}}));
    // IPs report; the platform decides (contract C8). A later EXIT is reported like the first.
    CHECK(g.w(EXIT, 0xFFFFFFFF, 5).outcome == access_outcome::ok);
    CHECK(g.w(EXIT, 0x80000001, 9).outcome == access_outcome::ok);
    CHECK(g.e.advance_to(12));
    CHECK(g.port(simctl::out_port_exit) == (seq{{4, 0}, {6, 0xFFFFFFFF}, {10, 0x80000001}}));
    CHECK(g.port(simctl::out_port_putc).empty());
    CHECK(g.faults.empty());
}

TEST_CASE("Section 3: PUTC and EXIT are write-only and read 0 with no record") {
    rig g;
    const auto a = g.r(PUTC, 2), b = g.r(EXIT, 3);
    CHECK(a.outcome == access_outcome::ok);
    CHECK(b.outcome == access_outcome::ok);
    CHECK_EQ(a.rdata, 0u);
    CHECK_EQ(b.rdata, 0u);
    CHECK(!g.e.next_deadline());
    CHECK(g.e.advance_to(10));
    CHECK(g.obs.records.empty());
    CHECK_EQ(g.e.stats().reads, 2u);
    // A debug read of a WO register transfers nothing.
    CHECK(!g.e.debug_read(EXIT, 4, 0xF, 11).transferred);
    CHECK(g.faults.empty());
}

TEST_CASE("MAP-06, MAP-03: holes read 0 and ignore writes; subword stores are undefined") {
    rig g;
    CHECK(g.w(0x08, 0x41, 2).outcome == access_outcome::hole);
    const auto h = g.r(0xFC, 3);
    CHECK(h.outcome == access_outcome::hole);
    CHECK_EQ(h.rdata, 0u);
    // "Word only" (section 3 map): a byte or halfword PUTC/EXIT, or partial enables, is MAP-03.
    const auto sb = g.w(PUTC, 0x41, 4, 1, 0x1);
    const auto sh = g.w(EXIT, 0, 5, 2, 0x3);
    const auto partial = g.w(EXIT, 0, 6, 4, 0x7);
    for (const auto* u : {&sb, &sh, &partial}) {
        CHECK(u->outcome == access_outcome::undefined_subword);
        CHECK_EQ(code(*u), std::string("undefined-subword"));
    }
    CHECK(g.e.advance_to(20));
    CHECK(g.obs.records.empty()); // nothing printed, nothing ended
    CHECK_EQ(g.e.stats().holes, 2u);
    CHECK_EQ(g.e.stats().undefined_accesses, 3u);
    CHECK_EQ(g.e.stats().writes, 0u);
}

TEST_CASE("KSB-04, K2, R4: a store in the first reset cycle is cancelled, with no record or fault") {
    // Run from 1; reset from 5 (edge 6 resets); run from 8; boot_hold from 12; run from 15.
    rig g(frame({{1, RUN}, {5, RST}, {8, RUN}, {12, HOLD}, {15, RUN}}));
    CHECK(g.w(PUTC, 'a', 4).outcome == access_outcome::ok); // commits at edge 5, before the reset
    CHECK(g.e.classify(5) == admission::first_reset_cycle);
    CHECK(g.w(EXIT, 7, 5).outcome == access_outcome::ok); // admitted (b); reset cancels it at 6
    const auto in_reset = g.w(EXIT, 9, 6);
    CHECK(in_reset.outcome == access_outcome::initiator_contract);
    CHECK_EQ(code(in_reset), std::string("access-during-reset"));
    CHECK(g.e.classify(12) == admission::first_hold_cycle);
    CHECK(g.w(PUTC, 'h', 12).outcome == access_outcome::ok); // (b'): commits normally at 13
    CHECK(g.w(EXIT, 3, 16).outcome == access_outcome::ok);
    CHECK(g.e.advance_to(30));
    CHECK(g.port(simctl::out_port_putc) == (seq{{5, 'a'}, {13, 'h'}}));
    CHECK(g.port(simctl::out_port_exit) == (seq{{17, 3}})); // the cancelled EXIT 7 never appears
    CHECK_EQ(g.e.stats().reset_cancels, 1u);
    CHECK_EQ(g.obs.infos_of("reset-cancel"), 1u);
    CHECK_EQ(g.faults.count(), 1u); // only the access during reset
    CHECK(g.faults.first() && g.faults.first()->code == "access-during-reset");
}

TEST_CASE("KSB-04: before the first reset edge a store is refused and reports nothing") {
    rig g;
    const auto early = g.w(EXIT, 0, 0);
    CHECK(early.outcome == access_outcome::initiator_contract);
    CHECK_EQ(code(early), std::string("access-before-reset"));
    CHECK(g.e.advance_to(5));
    CHECK(g.obs.records.empty());
    CHECK(g.core.ready());
}

TEST_CASE("Idle edges and reset edges change nothing and emit nothing") {
    rig g;
    CHECK(g.e.advance_to(1));
    CHECK(g.core.ready());
    CHECK(!g.core.next_output_edge(1));
    std::uint32_t none = 0;
    g.core.advance_idle(1000, RUN, &none);
    bool threw = false;
    try {
        g.core.advance_idle(1, RST, &none);
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(g.e.advance_to(1000));
    CHECK(g.obs.records.empty());
    CHECK_EQ(g.e.stats().reset_edges, 1u);
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
