// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-11-27
// Description : SPI master functional core tests on the shared edge engine.
// =============================================================================
// SPI master functional core and the shared edge engine, without SystemC.
// Expected values are typed by hand from Spec v1.2.1 (section 8 SPI master table, SPIM-01 to
// SPIM-07, section 3, MAP-03, MAP-06, KSB-03, KSB-04, RST-01 to RST-03) and Kalam IP contract 3
// (K2, R2, R4).
#include "../common/check.hpp"

#include <kalam/ip/engine.hpp>
#include <kalam/ip/spim/spim_core.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <stdexcept>
#include <string>
#include <vector>

using namespace kalam::ip;
namespace R = kalam::regs;
namespace D = kalam::regs::generated;
namespace M = kalam::ip::spim;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr std::uint64_t P = 10; // ticks per clock: edge k is at time 10k

constexpr std::uint32_t CTRL = 0x00, CLKDIV = 0x04, TXDATA = 0x08, RXDATA = 0x0C, STATUS = 0x10;
// CTRL bits (section 8 table).
constexpr std::uint32_t EN = 1u << 0, CPHA = 1u << 1, CPOL = 1u << 2, LSB = 1u << 3,
                        CS_ASSERT = 1u << 4, CS_SEL = 1u << 5;
constexpr std::uint32_t BUSY = 1u << 0, RX_VALID = 1u << 1; // STATUS bits

struct observer final : engine_observer {
    std::vector<output_record> records;
    std::vector<std::string> infos, errors;
    void deliver(const output_record& r) override { records.push_back(r); }
    void diagnostic(severity s, const char* code, const std::string&) override {
        (s == severity::info ? infos : errors).emplace_back(code);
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
    M::core core{D::soc_spim0};
    engine e;
    explicit rig(scripted_control f = standard_frame())
        : frame(std::move(f)), e("soc.spim0", core, frame, faults, obs, P) {
        e.power_on();
    }
    access_result w(std::uint32_t off, std::uint32_t v, std::uint64_t c, unsigned len = 4,
                    std::uint8_t en = 0xF) {
        return e.access(R::op::write, off, len, en, v, c);
    }
    access_result r(std::uint32_t off, std::uint64_t c) {
        return e.access(R::op::read, off, 4, 0xF, 0, c);
    }
    std::uint32_t rd(std::uint32_t off, std::uint64_t c) {
        const auto x = r(off, c);
        CHECK(x.outcome == access_outcome::ok);
        return x.rdata;
    }
    // The device's reply as a view records it: the MISO input from the start edge's time.
    void reply(std::uint64_t start_edge, std::uint32_t miso) {
        e.record_input(M::in_port_miso, start_edge * P, miso);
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

// A transfer record's value, typed field by field.
std::uint32_t frame_value(std::uint8_t mosi, bool cpha, bool cpol, std::uint32_t cs_n,
                          std::uint32_t clkdiv) {
    M::transfer t;
    t.mosi = mosi;
    t.cpha = cpha;
    t.cpol = cpol;
    t.cs_n = std::uint8_t(cs_n);
    t.clkdiv = std::uint8_t(clkdiv);
    return t.pack();
}

bool refused(const R::bank_desc& desc) {
    try {
        M::core c{desc};
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// The generated SPI master bank with one register changed.
struct altered {
    R::reg_desc regs[5];
    R::bank_desc desc;
    explicit altered(void (*change)(R::reg_desc*)) : desc(D::soc_spim0) {
        for (int i = 0; i < 5; ++i) regs[i] = D::soc_spim0.registers[i];
        change(regs);
        desc.registers = regs;
    }
};

struct null_sink final : output_sink {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> got;
    void emit(std::uint32_t p, std::uint32_t v) override { got.emplace_back(p, v); }
};

} // namespace

TEST_CASE("Construction: the section 8 SPI master bank is accepted, any other bank refused") {
    CHECK(!refused(D::soc_spim0));
    CHECK(refused(D::soc_gpio0));
    CHECK(refused(D::soc_spis0));
    R::bank_desc renamed = D::soc_spim0;
    renamed.ip = "gpio";
    CHECK(refused(renamed));
    R::bank_desc short_bank = D::soc_spim0;
    short_bank.count = 4;
    CHECK(refused(short_bank));
    CHECK(refused(altered([](R::reg_desc* r) { r[0].offset = 0x14; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[0].writable_mask = 0x1F; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[1].writable_mask = 0xFFF; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[1].on_write = R::write_effect::assign_gpio_out; })
                      .desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[2].mode = R::access::rw; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) {
                      r[2].on_write = R::write_effect::ignore_without_read_effect;
                  }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[3].on_read = R::read_effect::none; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[3].stored_mask = 0xFFFF; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[4].offset = 0x0C; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[4].computed_mask = 0; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[4].stored_mask = 0x3; }).desc));
}

TEST_CASE("RST-03, R2, section 3: reset values; chip selects idle from power-on; TXDATA reads 0") {
    rig g;
    CHECK_EQ(g.rd(CTRL, 1), 0u);
    CHECK_EQ(g.rd(CLKDIV, 2), 3u); // clk / 8
    CHECK_EQ(g.rd(TXDATA, 3), 0u);
    CHECK_EQ(g.rd(RXDATA, 4), 0u);
    CHECK_EQ(g.rd(STATUS, 5), 0u);
    CHECK(g.port(M::out_port_cs_n) == (seq{{0, 3}})); // power-on only; reset changes nothing
    CHECK(g.port(M::out_port_transfer).empty());
    CHECK(g.faults.empty());
}

TEST_CASE("SPIM-02, SPIM-06: BUSY from the instruction after TXDATA for 16 x (CLKDIV + 1) clocks; "
          "then BUSY falls, RXDATA loads and RX_VALID sets together") {
    rig g;
    g.w(CTRL, EN | CS_ASSERT, 1); // edge 2: select 0 low
    g.w(TXDATA, 0x1A5, 2);        // edge 3: the transfer starts; only bits [7:0] are sent
    CHECK_EQ(g.rd(STATUS, 3), BUSY);
    g.reply(3, 0x3C);
    // CLKDIV = 3: 64 clocks, so the completion edge is 3 + 64 = 67.
    CHECK_EQ(g.rd(RXDATA, 30), 0u); // nothing loaded while busy
    CHECK_EQ(g.rd(STATUS, 66), BUSY);
    CHECK_EQ(g.rd(STATUS, 67), RX_VALID);
    CHECK_EQ(g.rd(RXDATA, 68), 0x3Cu);
    CHECK_EQ(g.rd(STATUS, 69), 0u); // reading RXDATA cleared RX_VALID at edge 69
    CHECK(g.port(M::out_port_cs_n) == (seq{{0, 3}, {2, 2}}));
    CHECK(g.port(M::out_port_transfer) == (seq{{3, frame_value(0xA5, false, false, 2, 3)}}));
    CHECK_EQ(g.core.counted().transfers, 1u);
    CHECK_EQ(g.core.counted().completed, 1u);
    CHECK_EQ(g.core.counted().busy_cycles, 64u);
    CHECK(g.faults.empty());
}

TEST_CASE("SPIM-06: the duration follows CLKDIV, 0 and 255 included") {
    for (std::uint32_t div : {0u, 1u, 255u}) {
        rig g;
        g.w(CLKDIV, div, 1); // edge 2
        g.w(CTRL, EN, 2);    // edge 3
        g.w(TXDATA, 0x55, 3); // edge 4 starts
        const std::uint64_t done = 4 + 16 * (div + 1);
        CHECK_EQ(g.rd(STATUS, done - 1), BUSY);
        CHECK_EQ(g.rd(STATUS, done), RX_VALID);
        CHECK(g.port(M::out_port_transfer) == (seq{{4, frame_value(0x55, false, false, 3, div)}}));
    }
}

TEST_CASE("SPIM-05: TXDATA while CTRL.EN = 0 is ignored; no transfer starts and BUSY stays 0") {
    rig g;
    g.w(CTRL, CS_ASSERT, 1);
    g.w(TXDATA, 0x42, 2);
    CHECK_EQ(g.rd(STATUS, 3), 0u);
    CHECK_EQ(g.rd(STATUS, 100), 0u);
    CHECK(g.port(M::out_port_transfer).empty());
    CHECK_EQ(g.core.counted().tx_ignored_disabled, 1u);
    CHECK_EQ(g.core.counted().transfers, 0u);
}

TEST_CASE("SPIM-03, section 8: CTRL, CLKDIV and TXDATA writes while BUSY = 1 are ignored, up to "
          "the completion edge; the next one applies") {
    rig g;
    g.w(CLKDIV, 0, 1);      // 16-clock transfers
    g.w(CTRL, EN, 2);       // edge 3
    g.w(TXDATA, 0x11, 3);   // edge 4 starts; completion edge 20
    g.w(CTRL, EN | CPOL, 4); // edge 5: ignored
    g.w(CLKDIV, 9, 5);      // ignored
    g.w(TXDATA, 0x22, 6);   // ignored: no second transfer
    g.w(CTRL, EN | LSB, 19); // its edge is the completion edge: still ignored
    CHECK_EQ(g.rd(CTRL, 20), EN);
    CHECK_EQ(g.rd(CLKDIV, 21), 0u);
    g.w(CTRL, EN | CPHA, 22); // edge 23: applies
    CHECK_EQ(g.rd(CTRL, 23), EN | CPHA);
    CHECK(g.port(M::out_port_transfer) == (seq{{4, frame_value(0x11, false, false, 3, 0)}}));
    CHECK_EQ(g.core.counted().config_ignored_busy, 3u);
    CHECK_EQ(g.core.counted().tx_ignored_busy, 1u);
}

TEST_CASE("SPIM-07: RX_VALID survives a transfer start; a completion overwrites RXDATA with no "
          "overrun flag; an RXDATA read on the completion clock returns the old byte and "
          "RX_VALID ends set") {
    rig g;
    g.w(CLKDIV, 0, 1);
    g.w(CTRL, EN, 2);
    g.w(TXDATA, 0x01, 3); // edge 4 starts, completes at edge 20
    g.reply(4, 0xA1);
    CHECK_EQ(g.rd(STATUS, 20), RX_VALID);
    g.w(TXDATA, 0x02, 21); // edge 22 starts, completes at edge 38; RX_VALID not cleared
    g.reply(22, 0xB2);
    CHECK_EQ(g.rd(STATUS, 22), BUSY | RX_VALID);
    CHECK_EQ(g.rd(STATUS, 38), RX_VALID);
    CHECK_EQ(g.rd(RXDATA, 39), 0xB2u); // overwritten; nothing records the lost 0xA1
    g.w(TXDATA, 0x03, 40); // edge 41 starts, completes at edge 57
    g.reply(41, 0xC3);
    CHECK_EQ(g.rd(STATUS, 41), BUSY); // the read in cycle 39 cleared RX_VALID at edge 40
    CHECK_EQ(g.rd(RXDATA, 56), 0xB2u); // read on the clock the transfer completes: old byte
    CHECK_EQ(g.rd(STATUS, 57), RX_VALID); // completion wins over the read's clear
    CHECK_EQ(g.rd(RXDATA, 58), 0xC3u);
    CHECK_EQ(g.rd(STATUS, 59), 0u);
    CHECK(g.faults.empty());
}

TEST_CASE("SPIM-01: modes and bit order reach the frame; LSB-first reverses both directions") {
    rig g;
    g.w(CLKDIV, 0, 1);
    g.w(CTRL, EN | CPHA | CPOL | LSB | CS_ASSERT | CS_SEL, 2); // mode 3, LSB first, select 1
    g.w(TXDATA, 0x01, 3); // wire order: 1000_0000
    g.reply(4, 0x03);     // wire order 0000_0011: the last two bits on MISO were 1
    CHECK_EQ(g.rd(RXDATA, 21), 0xC0u);
    g.w(CTRL, EN | CPOL | CS_ASSERT, 22); // mode 2, MSB first, select 0
    g.w(TXDATA, 0x01, 23);
    g.reply(24, 0x03);
    CHECK_EQ(g.rd(RXDATA, 41), 0x03u);
    CHECK(g.port(M::out_port_transfer) == (seq{{4, frame_value(0x80, true, true, 1, 0)},
                                                {24, frame_value(0x01, false, true, 2, 0)}}));
    CHECK(g.port(M::out_port_cs_n) == (seq{{0, 3}, {3, 1}, {23, 2}}));
    for (unsigned v = 0; v < 256; ++v) {
        CHECK_EQ(M::wire_order(M::wire_order(std::uint8_t(v), true), true), std::uint8_t(v));
        CHECK_EQ(M::wire_order(std::uint8_t(v), false), std::uint8_t(v));
    }
    CHECK_EQ(M::wire_order(0x12, true), std::uint8_t(0x48));
}

TEST_CASE("SPIM-04: only CS_ASSERT drives a select low, CS_SEL picks it, and it stays across "
          "transfers; a record only when the lines change") {
    rig g;
    g.w(CLKDIV, 0, 1);
    g.w(CTRL, EN, 2);                       // no select change
    g.w(CTRL, EN | CS_SEL, 3);              // CS_SEL without CS_ASSERT: none low
    g.w(CTRL, EN | CS_SEL | CS_ASSERT, 4);  // edge 5: select 1 low
    g.w(TXDATA, 0xAA, 5);                   // edge 6..22
    g.w(TXDATA, 0xBB, 23);                  // edge 24..40, still selected
    g.w(CTRL, EN | CS_ASSERT, 41);          // edge 42: select 0 instead
    g.w(CTRL, EN, 42);                      // edge 43: none
    CHECK(g.e.advance_to(43));
    CHECK(g.port(M::out_port_cs_n) == (seq{{0, 3}, {5, 1}, {42, 2}, {43, 3}}));
    CHECK(g.port(M::out_port_transfer) == (seq{{6, frame_value(0xAA, false, false, 1, 0)},
                                                {24, frame_value(0xBB, false, false, 1, 0)}}));
}

TEST_CASE("RST-01, RST-02, R4: reset ends a transfer and releases the selects; a TXDATA store in "
          "the first reset cycle is cancelled; boot_hold resets nothing") {
    // Run from 1; reset in cycles 10..11 (edges 11, 12 reset); run from 12; hold 30..39.
    rig g(frame({{1, RUN}, {10, RST}, {12, RUN}, {30, HOLD}, {40, RUN}}));
    g.w(CTRL, EN | CS_ASSERT, 1);
    g.w(TXDATA, 0x5A, 2); // edge 3 starts; 64 clocks, cut short by the reset edge 11
    g.w(TXDATA, 0x77, 10); // first reset cycle: admitted, cancelled at edge 11
    CHECK_EQ(g.rd(STATUS, 12), 0u);
    CHECK_EQ(g.rd(CTRL, 13), 0u);
    CHECK_EQ(g.rd(CLKDIV, 14), 3u);
    CHECK(g.port(M::out_port_cs_n) == (seq{{0, 3}, {2, 2}, {11, 3}}));
    CHECK(g.port(M::out_port_transfer) == (seq{{3, frame_value(0x5A, false, false, 2, 3)}}));
    CHECK_EQ(g.core.counted().aborted_by_reset, 1u);
    CHECK_EQ(g.core.counted().completed, 0u);
    CHECK_EQ(g.e.stats().reset_cancels, 1u);
    // RST-02: a transfer started before boot_hold keeps running and completes during it.
    g.w(CLKDIV, 0, 15);
    g.w(CTRL, EN, 16);
    g.w(TXDATA, 0x66, 20); // edge 21 starts, completes at edge 37, inside the hold
    g.reply(21, 0x99);
    CHECK_EQ(g.rd(STATUS, 41), RX_VALID);
    CHECK_EQ(g.rd(RXDATA, 42), 0x99u);
    CHECK(g.faults.empty());
}

TEST_CASE("Section 3, MAP-03, MAP-06, KSB-03: RO writes ignored without the read effect; holes "
          "succeed; sub-word access is undefined; only an RXDATA read clears RX_VALID") {
    rig g;
    g.w(CLKDIV, 0, 1);
    g.w(CTRL, EN, 2);
    g.w(TXDATA, 0x01, 3);
    g.reply(4, 0xEE);
    CHECK_EQ(g.rd(STATUS, 20), RX_VALID);
    CHECK(g.w(RXDATA, 0, 21).outcome == access_outcome::ok); // ignored, RX_VALID kept
    CHECK(g.w(STATUS, 0, 22).outcome == access_outcome::ok);
    CHECK_EQ(g.rd(STATUS, 23), RX_VALID);
    CHECK_EQ(g.rd(RXDATA, 24), 0xEEu);
    const auto hole = g.r(0x14, 25);
    CHECK(hole.outcome == access_outcome::hole);
    CHECK_EQ(hole.rdata, 0u);
    CHECK(g.w(0x80, 1, 26).outcome == access_outcome::hole);
    CHECK(g.w(TXDATA, 0x01, 27, 1, 0x1).outcome == access_outcome::undefined_subword);
    CHECK_EQ(g.rd(STATUS, 28), 0u); // no transfer from the byte store; RX_VALID cleared at 25
    CHECK(g.port(M::out_port_transfer).size() == 1);
}

TEST_CASE("K2: accesses before the first reset edge are refused") {
    rig g(frame({{3, RUN}}));
    CHECK(g.w(TXDATA, 1, 1).outcome == access_outcome::initiator_contract);
    CHECK(g.port(M::out_port_transfer).empty());
}

TEST_CASE("Contract 3: advance_idle(n) equals n steps, through and past a completion") {
    for (std::uint64_t n : {1ull, 5ull, 15ull, 16ull, 17ull, 40ull}) {
        M::core a{D::soc_spim0}, b{D::soc_spim0};
        null_sink sa, sb;
        const std::uint32_t miso = 0x5C;
        auto start = [&](M::core& c, null_sink& s) {
            c.step(edge_input{1, RST, &miso, 1, nullptr, nullptr}, s);
            auto div = c.registers().plan_write(1, 0, 0, 2);
            c.step(edge_input{2, RUN, &miso, 1, &div, nullptr}, s);
            auto en = c.registers().plan_write(0, EN, 0, 3);
            c.step(edge_input{3, RUN, &miso, 1, &en, nullptr}, s);
            auto tx = c.registers().plan_write(2, 0x33, 0, 4);
            c.step(edge_input{4, RUN, &miso, 1, &tx, nullptr}, s);
        };
        start(a, sa);
        start(b, sb);
        a.advance_idle(n, RUN, &miso);
        for (std::uint64_t i = 0; i < n; ++i)
            b.step(edge_input{5 + i, RUN, &miso, 1, nullptr, nullptr}, sb);
        CHECK_EQ(a.busy(), b.busy());
        CHECK_EQ(a.remaining(), b.remaining());
        CHECK_EQ(a.registers().peek(3).value, b.registers().peek(3).value);
        CHECK_EQ(a.registers().peek(4).value, b.registers().peek(4).value);
        CHECK_EQ(a.counted().busy_cycles, b.counted().busy_cycles);
        CHECK_EQ(a.counted().completed, b.counted().completed);
        CHECK(sa.got == sb.got);
        CHECK_EQ(a.busy(), n < 16);
    }
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
