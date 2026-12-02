// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-12-01
// Description : I2C slave functional core and edge engine tests.
// =============================================================================
// I2C slave functional core and the shared edge engine, without SystemC.
// Expected values are typed by hand from Spec v1.2 (section 9 I2C slave table and external master
// protocol, I2CS-01 to I2CS-08, TOP-02, TOP-03, section 3, MAP-03, MAP-06, RST-01 to RST-03), the
// I2C master's quarter protocol (I2CM-07, as the reference RTL's description states it) and
// Kalam IP contract 3 (K2). Where the Spec does not name the edge, the expected edge is the one the
// reference RTL (kit v1.2.2) acts on (provisional): a line change driven in cycle c is acted on at
// edge c + 3.
#include "../common/check.hpp"

#include <kalam/ip/engine.hpp>
#include <kalam/ip/i2cs/i2cs_core.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <stdexcept>
#include <string>
#include <vector>

using namespace kalam::ip;
namespace R = kalam::regs;
namespace D = kalam::regs::generated;
namespace S = kalam::ip::i2cs;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr std::uint64_t P = 10; // ticks per clock: edge k is at time 10k

constexpr std::uint32_t REG0 = 0x00, REG3 = 0x0C, REG4 = 0x10, REG5 = 0x14, REG6 = 0x18,
                        REG7 = 0x1C, ADDR = 0x20, STATUS = 0x24;
constexpr std::uint32_t MW = 1u << 0, ADDRESSED = 1u << 1; // STATUS bits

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
    S::core core{D::soc_i2cs0};
    engine e;
    bool scl = true, sda = true; // the master's drive
    explicit rig(scripted_control f = standard_frame())
        : frame(std::move(f)), e("soc.i2cs0", core, frame, faults, obs, P) {
        drive(0, true, true); // TOP-02: the pull-ups hold both lines high
        e.power_on();
    }
    // The master drives these levels from cycle `edge` on.
    void drive(std::uint64_t edge, bool c, bool d) {
        e.record_input(S::in_port_scl, edge * P, c);
        e.record_input(S::in_port_sda, edge * P, d);
        scl = c;
        sda = d;
    }
    // One master command from edge `first`, its drive from master_schedule (tested below).
    S::schedule cmd(S::bus_op op, std::uint64_t first, std::uint8_t byte = 0, bool nack = false,
                    std::uint32_t q = 4, std::uint32_t w = 0) {
        const auto s = S::master_schedule({op, byte, nack}, {q, w, 2}, first, scl, sda);
        for (const auto& d : s.drives) drive(d.edge, d.scl, d.sda);
        return s;
    }
    S::schedule start(std::uint64_t first) { return cmd(S::bus_op::start, first); }
    S::schedule stop(std::uint64_t first) { return cmd(S::bus_op::stop, first); }
    S::schedule write(std::uint64_t first, std::uint8_t b) { return cmd(S::bus_op::write, first, b); }
    S::schedule read(std::uint64_t first, bool nack) {
        return cmd(S::bus_op::read, first, 0, nack);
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
    bool ok(std::uint32_t off, std::uint32_t v, std::uint64_t c) {
        return w(off, v, c).outcome == access_outcome::ok;
    }
    // The slave's SDA drive after edge c.
    bool oe(std::uint64_t c) {
        e.advance_to(c);
        return core.bus_logic().sda_oe;
    }
    const S::counts& counted(std::uint64_t c) {
        e.advance_to(c);
        return core.counted();
    }
};

bool refused(const R::bank_desc& desc) {
    try {
        S::core c{desc};
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// The generated I2C slave bank with one register changed.
struct altered {
    R::reg_desc regs[10];
    R::bank_desc desc;
    explicit altered(void (*change)(R::reg_desc*)) : desc(D::soc_i2cs0) {
        for (int i = 0; i < 10; ++i) regs[i] = D::soc_i2cs0.registers[i];
        change(regs);
        desc.registers = regs;
    }
};

struct null_sink final : output_sink {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> got;
    void emit(std::uint32_t p, std::uint32_t v) override { got.emplace_back(p, v); }
};

using drives = std::vector<S::line_drive>;
bool same(const drives& a, const drives& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].edge != b[i].edge || a[i].scl != b[i].scl || a[i].sda != b[i].sda) return false;
    return true;
}

// The byte the master reads from the slave's SDA drive at its 8 samples (released reads 1).
std::uint8_t byte_of(const std::vector<bool>& oe) {
    std::uint8_t v = 0;
    for (unsigned b = 0; b < 8; ++b)
        if (!oe[b]) v = std::uint8_t(v | (0x80u >> b));
    return v;
}

} // namespace

TEST_CASE("Construction: the section 9 I2C slave bank is accepted, any other bank refused") {
    CHECK(!refused(D::soc_i2cs0));
    CHECK(refused(D::soc_i2cm0));
    R::bank_desc other_kind = D::soc_i2cs0; // the slave's own table under another IP's name
    other_kind.ip = "i2c_master";
    CHECK(refused(other_kind));
    CHECK(refused(altered([](R::reg_desc* r) { r[3].offset = 0x0D; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) {
                      r[5].on_write = R::write_effect::assign_address_effective_at_next_start;
                  }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[7].writable_mask = 0x7F; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[8].writable_mask = 0x3F; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[8].reset_type = R::reset_kind::unspecified; })
                      .desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[9].w1c_mask = 0; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[9].computed_mask = 0; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[9].on_read = R::read_effect::latch_high; }).desc));
}

TEST_CASE("I2CM-07: the master's drive, quarter by quarter: START, WRITE with the ACK sample, READ "
          "with NACK, STOP and a repeated START") {
    // START with both lines released, Q = 4: SDA falls at q2 (edge 18), SCL at q3 (22); 1 bit.
    auto s = S::master_schedule({S::bus_op::start, 0, false}, {4, 0, 2}, 10, true, true);
    CHECK(same(s.drives, drives{{18, true, false}, {22, false, false}}));
    CHECK(s.samples.empty());
    CHECK_EQ(s.end, 26u);
    // Repeated START with SCL low and SDA released: SCL rises at q1 first.
    s = S::master_schedule({S::bus_op::start, 0, false}, {4, 0, 2}, 10, false, true);
    CHECK(same(s.drives, drives{{14, true, true}, {18, true, false}, {22, false, false}}));
    // WRITE 0xA5 with PRESC = 0: Q = 1, W = 2, a bit is 6 clocks; q0 +0, q1 +1, q2 +4, q3 +5.
    s = S::master_schedule({S::bus_op::write, 0xA5, false}, {1, 2, 2}, 26, false, false);
    CHECK_EQ(s.drives.size(), 7u + 18u); // 7 SDA changes (none in bits 4 and 8), 9 SCL pulses
    CHECK(same(drives(s.drives.begin(), s.drives.begin() + 6),
               drives{{26, false, true}, {27, true, true}, {31, false, true},
                      {32, false, false}, {33, true, false}, {37, false, false}}));
    // Bit 7 of 0xA5 is 1, so the ACK bit's release changes nothing at edge 74.
    CHECK(same(drives(s.drives.end() - 2, s.drives.end()),
               drives{{75, true, true}, {79, false, true}}));
    CHECK(s.samples == std::vector<std::uint64_t>{75}); // q2 = 78, through 2 flops: cycle 75
    CHECK_EQ(s.end, 80u);
    // READ with NACK, Q = 2: SDA stays released; samples at q2 - 3 of bits 0 to 7.
    s = S::master_schedule({S::bus_op::read, 0, true}, {2, 0, 2}, 0, false, true);
    CHECK_EQ(s.drives.size(), 18u);
    CHECK(s.samples == (std::vector<std::uint64_t>{1, 9, 17, 25, 33, 41, 49, 57}));
    CHECK_EQ(s.end, 72u);
    // READ with ACK: SDA pulled low in bit 8.
    s = S::master_schedule({S::bus_op::read, 0, false}, {2, 0, 2}, 0, false, true);
    CHECK(same(drives(s.drives.end() - 3, s.drives.end()),
               drives{{64, false, false}, {66, true, false}, {70, false, false}}));
    // WRITE 0xA4: bit 7 is 0, so the ACK bit's quarter 0 (edge 64) releases SDA for the slave.
    s = S::master_schedule({S::bus_op::write, 0xA4, false}, {2, 0, 2}, 0, false, true);
    CHECK(same(drives(s.drives.end() - 4, s.drives.end()),
               drives{{62, false, false}, {64, false, true}, {66, true, true}, {70, false, true}}));
    // STOP: SDA low at q0, SCL high at q1, SDA released at q2; the command ends after 1 bit.
    s = S::master_schedule({S::bus_op::stop, 0, false}, {2, 0, 2}, 100, false, true);
    CHECK(same(s.drives, drives{{100, false, false}, {102, true, false}, {104, true, true}}));
    CHECK_EQ(s.end, 108u);
    bool threw = false;
    try {
        S::master_schedule({S::bus_op::stop, 0, false}, {0, 0, 2}, 0, true, true);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE("RST-03, section 3: reset values; ADDR 0x42; the slave drives nothing after reset") {
    rig g;
    for (std::uint32_t off = REG0; off <= REG7; off += 4) CHECK_EQ(g.rd(off, 2 + off), 0u);
    CHECK_EQ(g.rd(ADDR, 40), 0x42u);
    CHECK_EQ(g.rd(STATUS, 41), 0u);
    CHECK(!g.oe(42));
    CHECK(g.obs.records.empty());
    CHECK(g.faults.empty());
}

TEST_CASE("I2CS-01, I2CS-02, I2CS-05, I2CS-07, TOP-03: an addressed write; each event acts 3 edges "
          "after the line change; ADDRESSED from the address byte to STOP") {
    rig g;
    g.start(10);             // SDA falls at 18: START acted on at edge 21
    CHECK_EQ(g.counted(20).starts, 0u);
    CHECK_EQ(g.counted(21).starts, 1u);
    g.write(26, 0x42 << 1);  // bit 7's SCL fall at 26 + 112 + 12 = 150: matched at edge 153
    CHECK_EQ(g.rd(STATUS, 152), 0u);
    CHECK(!g.oe(152));
    CHECK_EQ(g.rd(STATUS, 153), ADDRESSED);
    CHECK(g.oe(153));        // ACK: SDA pulled low until the ACK bit's SCL fall (166) is acted on
    CHECK(g.oe(168));
    CHECK(!g.oe(169));
    g.write(170, 0x03);      // pointer byte; matched edge 170 + 127 = 297
    CHECK_EQ(g.counted(296).pointer_bytes, 0u);
    CHECK_EQ(g.counted(297).pointer_bytes, 1u);
    CHECK(g.oe(297));
    g.write(314, 0x5A);      // data byte: written on edge 441, after all 8 bits (I2CS-07)
    CHECK_EQ(g.rd(STATUS, 439), ADDRESSED);
    CHECK_EQ(g.rd(REG3, 440), 0u);
    CHECK_EQ(g.rd(REG3, 441), 0x5Au);
    CHECK_EQ(g.rd(STATUS, 442), ADDRESSED | MW); // I2CS-08
    g.stop(458);             // SDA rises at 466 with SCL high: STOP acted on at edge 469
    CHECK_EQ(g.rd(STATUS, 468), ADDRESSED | MW);
    CHECK_EQ(g.rd(STATUS, 469), MW);
    const auto& c = g.counted(500);
    CHECK_EQ(c.starts, 1u);
    CHECK_EQ(c.stops, 1u);
    CHECK_EQ(c.address_matches, 1u);
    CHECK_EQ(c.bytes_written, 1u);
    CHECK_EQ(c.discarded_bytes, 0u); // the STOP's own SCL rise is not a data bit
    CHECK(!g.oe(500));
    CHECK(g.faults.empty());
}

TEST_CASE("I2CS-01, I2CS-05: a read; the pointer selects the first register and advances after "
          "each byte; the byte is captured on the edge that acts on the ACK's SCL fall") {
    rig g;
    CHECK(g.ok(REG5, 0xC3, 2));
    CHECK(g.ok(REG6, 0x3C, 3));
    g.start(10);
    g.write(26, 0x42 << 1);
    g.write(170, 0x05);       // pointer 5
    g.start(314);             // repeated START: SCL rises at 318, SDA falls at 322: acted on 325
    CHECK_EQ(g.counted(325).starts, 2u);
    CHECK_EQ(g.counted(325).discarded_bytes, 0u);
    const auto addr = g.write(330, (0x42 << 1) | 1); // matched at 457
    CHECK(g.oe(addr.samples[0])); // ACK at the master's sample, cycle 463
    // The ACK bit's SCL fall (470) is acted on at 473: REG5 is captured and bit 7 driven.
    CHECK_EQ(g.counted(472).bytes_sent, 0u);
    CHECK_EQ(g.counted(473).bytes_sent, 1u);
    CHECK(!g.core.loads().empty() && g.core.loads().back().edge == 473u &&
          g.core.loads().back().byte == 0xC3u);
    CHECK(!g.oe(473));        // bit 7 of 0xC3 is 1: released
    // What the slave drives at each of the next READ's samples, predicted from edge 474.
    g.e.advance_to(474);
    const auto rd = S::master_schedule({S::bus_op::read, 0, false}, {4, 0, 2}, 474, g.scl, g.sda);
    const auto p = g.core.predict(474, g.scl, g.sda, rd.drives, rd.samples);
    CHECK_EQ(byte_of(p.sda_oe), 0xC3u);
    CHECK(p.loads.empty()); // the next byte is captured after the last sample
    // The same prediction for every edge of the READ, the next byte's capture included.
    std::vector<std::uint64_t> every;
    for (std::uint64_t c = 475; c <= rd.end; ++c) every.push_back(c);
    const auto all = g.core.predict(474, g.scl, g.sda, rd.drives, every);
    g.read(474, false);     // ACK: REG6 captured on 617 (ACK bit's SCL fall at 614)
    std::size_t differ = 0;
    std::uint64_t sent616 = 99, sent617 = 99;
    for (std::size_t i = 0; i < every.size(); ++i) { // edge by edge, in order
        differ += g.oe(every[i]) != bool(all.sda_oe[i]);
        if (every[i] == 616) sent616 = g.core.counted().bytes_sent;
        if (every[i] == 617) sent617 = g.core.counted().bytes_sent;
    }
    CHECK_EQ(differ, 0u);
    for (std::size_t b = 0; b < 8; ++b)
        CHECK_EQ(bool(all.sda_oe[rd.samples[b] - 475]), bool(p.sda_oe[b]));
    CHECK(all.loads.size() == 1 && all.loads[0].edge == 617u && all.loads[0].byte == 0x3Cu);
    CHECK_EQ(sent616, 1u);
    CHECK_EQ(sent617, 2u);
    CHECK_EQ(g.core.bus_logic().pointer, 6u);
    g.read(618, true);      // NACK: the read ends at 761, the pointer at 7
    CHECK_EQ(g.counted(760).master_nacks, 0u);
    CHECK_EQ(g.counted(761).master_nacks, 1u);
    CHECK_EQ(g.core.bus_logic().pointer, 7u);
    CHECK(g.core.bus_logic().st == S::phase::idle);
    CHECK_EQ(g.rd(STATUS, 762), ADDRESSED); // ADDRESSED until STOP
    g.stop(762);
    CHECK_EQ(g.rd(STATUS, 780), 0u);
    CHECK(g.faults.empty());
}

TEST_CASE("I2CS-04, I2CS-08: on the same edge the external master's write wins over the core's, "
          "and setting MASTER_WROTE wins over clearing it") {
    rig g;
    g.start(10);
    g.write(26, 0x42 << 1);
    g.write(170, 0x03);
    g.write(314, 0x5A);           // written on edge 441
    g.write(458, 0x66);           // REG4, written on edge 585
    CHECK(g.ok(REG3, 0x11, 440)); // the core's store, also on edge 441
    CHECK_EQ(g.rd(REG3, 441), 0x5Au);
    CHECK_EQ(g.counted(441).external_write_wins, 1u);
    CHECK(g.ok(STATUS, MW, 500)); // W1C on edge 501
    CHECK_EQ(g.rd(STATUS, 501), ADDRESSED);
    CHECK(g.ok(STATUS, MW, 584)); // the clear on edge 585 loses
    CHECK_EQ(g.rd(STATUS, 585), ADDRESSED | MW);
    CHECK_EQ(g.rd(REG4, 586), 0x66u);
    CHECK_EQ(g.counted(586).master_wrote_set_wins, 1u);
    CHECK(g.ok(REG3, 0x22, 590)); // without a master write the core's store lands (edge 591)
    CHECK_EQ(g.rd(REG3, 591), 0x22u);
    CHECK(g.faults.empty());
}

TEST_CASE("I2CS-05: the pointer wraps from 7 to 0") {
    rig g;
    g.start(10);
    g.write(26, 0x42 << 1);
    g.write(170, 0x0F); // pointer 15 mod 8 = 7
    g.write(314, 0xA7);
    g.write(458, 0xB0);
    CHECK_EQ(g.rd(REG7, 600), 0xA7u);
    CHECK_EQ(g.rd(REG0, 601), 0xB0u);
    CHECK_EQ(g.core.bus_logic().pointer, 1u);
}

TEST_CASE("I2CS-01: another address is not acknowledged and the slave ignores the bus until the "
          "next START") {
    rig g;
    g.start(10);
    const auto a = g.write(26, 0x43 << 1);
    CHECK(!g.oe(a.samples[0])); // NACK
    g.write(170, 0x02);         // not a pointer: ignored
    g.write(314, 0x99);
    CHECK_EQ(g.rd(0x08, 460), 0u); // REG2
    CHECK_EQ(g.rd(STATUS, 461), 0u);
    const auto& c = g.counted(462);
    CHECK_EQ(c.other_addresses, 1u);
    CHECK_EQ(c.address_matches, 0u);
    CHECK_EQ(c.pointer_bytes, 0u);
    CHECK_EQ(c.bytes_written, 0u);
}

TEST_CASE("I2CS-06: an ADDR write while addressed takes effect at the next START; the current "
          "transaction completes at the old address; a write on the START's edge counts") {
    rig g;
    g.start(10);
    g.write(26, 0x42 << 1);
    g.write(170, 0x01);
    g.write(314, 0x77);
    CHECK(g.ok(ADDR, 0x10, 200)); // while addressed
    CHECK_EQ(g.rd(ADDR, 201), 0x10u);
    CHECK_EQ(g.rd(0x04, 442), 0x77u); // REG1: the transaction completed at 0x42
    CHECK_EQ(g.rd(STATUS, 443), ADDRESSED | MW);
    g.stop(458);
    g.start(474);                     // acted on at 474 + 11 = 485
    const auto old_a = g.write(490, 0x42 << 1);
    // Not addressed, after the START: the reference RTL takes ADDR at each START, so this store
    // too waits for the next one (provisional).
    CHECK(g.ok(ADDR, 0x42, 500));
    CHECK(!g.oe(old_a.samples[0])); // compared with 0x10
    g.start(634);                     // repeated START, acted on at 634 + 11 = 645
    CHECK(g.ok(ADDR, 0x21, 644));     // stored on the START's edge 645: in force for this START
    const auto new_a = g.write(650, 0x21 << 1);
    CHECK(g.oe(new_a.samples[0]));
    CHECK_EQ(g.rd(STATUS, 800), ADDRESSED | MW);
    CHECK_EQ(g.counted(800).other_addresses, 1u);
    CHECK_EQ(g.counted(800).address_matches, 2u);
}

TEST_CASE("TOP-02: the slave sees SDA as the wired-AND of both drives: releasing its ACK while SCL "
          "is high is a STOP") {
    rig g;
    g.start(10);
    g.write(26, 0x42 << 1); // ACK from 153; the ACK bit's SCL fall (166) is acted on at 169
    g.drive(167, true, true); // SCL high again before the slave releases SDA
    CHECK_EQ(g.rd(STATUS, 171), ADDRESSED);
    CHECK_EQ(g.rd(STATUS, 172), 0u); // released at 169, seen rising at 172 with SCL high
    CHECK_EQ(g.counted(172).stops, 1u);
}

TEST_CASE("I2CS-07: a START or STOP before all 8 bits discards the byte") {
    rig g;
    g.start(10);
    g.write(26, 0x42 << 1);
    g.write(170, 0x02);
    // Three bits of a data byte (bits are 16 clocks), then a repeated START from SCL low.
    const auto s = S::master_schedule({S::bus_op::write, 0xFF, false}, {4, 0, 2}, 314, g.scl, g.sda);
    for (const auto& d : s.drives)
        if (d.edge < 314 + 48) g.drive(d.edge, d.scl, d.sda);
    g.start(362); // 3 bits and the START's own SCL rise
    g.write(378, 0x42 << 1);
    g.write(522, 0x02);
    const auto t = S::master_schedule({S::bus_op::write, 0xFF, false}, {4, 0, 2}, 666, g.scl, g.sda);
    for (const auto& d : t.drives)
        if (d.edge < 666 + 32) g.drive(d.edge, d.scl, d.sda);
    g.stop(698);  // 2 bits and the STOP's own SCL rise
    CHECK_EQ(g.counted(400).discarded_bytes, 1u);
    CHECK_EQ(g.rd(0x08, 401), 0u); // REG2 unchanged
    CHECK_EQ(g.rd(STATUS, 402), 0u);
    CHECK_EQ(g.counted(720).discarded_bytes, 2u);
    CHECK_EQ(g.rd(0x08, 721), 0u);
    CHECK_EQ(g.rd(STATUS, 722), 0u);
    CHECK_EQ(g.counted(722).bytes_written, 0u);
}

TEST_CASE("RST-01, RST-02: reset ends a transaction and returns every register and flop to its "
          "reset value; boot_hold resets nothing") {
    rig g(frame({{1, RUN}, {200, RST}, {202, RUN}, {300, HOLD}, {800, RUN}}));
    CHECK(g.ok(ADDR, 0x11, 2));
    CHECK(g.ok(REG3, 0x33, 3));
    g.start(10);
    g.write(26, 0x11 << 1);       // matched at 153
    CHECK_EQ(g.rd(STATUS, 160), ADDRESSED);
    // Reset in cycles 200..201 (edges 201, 202 reset) while the slave drives nothing.
    CHECK_EQ(g.rd(STATUS, 202), 0u);
    CHECK_EQ(g.rd(ADDR, 203), 0x42u);
    CHECK_EQ(g.rd(REG3, 204), 0u);
    g.stop(210);
    // RST-02: a transaction during boot_hold runs (held 300..799; the byte lands at 741).
    g.start(310);
    g.write(326, 0x42 << 1);
    g.write(470, 0x00);
    g.write(614, 0xE1);
    CHECK_EQ(g.counted(740).bytes_written, 0u);
    CHECK_EQ(g.counted(741).bytes_written, 1u);
    CHECK_EQ(g.rd(REG0, 810), 0xE1u);
    CHECK_EQ(g.rd(STATUS, 811), ADDRESSED | MW);
    CHECK(g.faults.empty());
}

TEST_CASE("Section 3, MAP-03, MAP-06: RO bits ignore writes; holes succeed; sub-word access is "
          "undefined and stores nothing") {
    rig g;
    CHECK(g.ok(STATUS, ADDRESSED, 2));
    CHECK_EQ(g.rd(STATUS, 3), 0u);
    CHECK(g.ok(ADDR, 0xFF, 4));
    CHECK_EQ(g.rd(ADDR, 5), 0x7Fu);
    CHECK(g.ok(REG3, 0x1234, 6));
    CHECK_EQ(g.rd(REG3, 7), 0x34u);
    const auto hole = g.r(0x28, 8);
    CHECK(hole.outcome == access_outcome::hole);
    CHECK_EQ(hole.rdata, 0u);
    CHECK(g.w(0xFC, 1, 9).outcome == access_outcome::hole);
    CHECK(g.w(REG0, 0x55, 10, 1, 0x1).outcome == access_outcome::undefined_subword);
    CHECK_EQ(g.rd(REG0, 11), 0u);
}

TEST_CASE("K2: accesses before the first reset edge are refused") {
    rig g(frame({{3, RUN}}));
    CHECK(g.w(REG0, 1, 1).outcome == access_outcome::initiator_contract);
}

TEST_CASE("Contract 3: advance_idle(n) equals n steps, through a START, an address byte and its "
          "ACK, and past the bus settling") {
    // A master that pulls SDA low with SCL high (START), then SCL low; edges from 2.
    const std::uint32_t idle[2] = {1, 1}, start[2] = {1, 0}, low[2] = {0, 0};
    for (std::uint64_t n : {1ull, 2ull, 3ull, 4ull, 5ull, 6ull, 9ull, 40ull}) {
        S::core a{D::soc_i2cs0}, b{D::soc_i2cs0};
        null_sink sa, sb;
        auto begin = [&](S::core& c, null_sink& s) {
            c.step(edge_input{1, RST, idle, 2, nullptr, nullptr}, s);
            c.step(edge_input{2, RUN, start, 2, nullptr, nullptr}, s);
            c.step(edge_input{3, RUN, start, 2, nullptr, nullptr}, s);
        };
        begin(a, sa);
        begin(b, sb);
        a.advance_idle(n, RUN, low);
        for (std::uint64_t i = 0; i < n; ++i)
            b.step(edge_input{4 + i, RUN, low, 2, nullptr, nullptr}, sb);
        const auto &x = a.bus_logic(), &y = b.bus_logic();
        CHECK(x.st == y.st);
        CHECK_EQ(x.scl1, y.scl1);
        CHECK_EQ(x.scl3, y.scl3);
        CHECK_EQ(x.sda3, y.sda3);
        CHECK_EQ(x.bits, y.bits);
        CHECK_EQ(a.counted().starts, b.counted().starts);
        CHECK(sa.got.empty() && sb.got.empty());
        CHECK_EQ(a.counted().starts, 1u); // the START is acted on at edge 4
    }
    // A whole addressed write through advance_idle against one step per edge.
    rig g, h;
    for (rig* r : {&g, &h}) {
        r->start(10);
        r->write(26, 0x42 << 1);
        r->write(170, 0x04);
        r->write(314, 0x9C);
        r->stop(458);
    }
    for (std::uint64_t c = 2; c <= 600; ++c) h.e.advance_to(c);
    g.e.advance_to(600);
    CHECK_EQ(g.rd(REG4, 601), h.rd(REG4, 601));
    CHECK_EQ(g.rd(REG4, 602), 0x9Cu);
    CHECK_EQ(g.rd(STATUS, 603), h.rd(STATUS, 603));
    CHECK_EQ(g.counted(604).bytes_written, h.counted(604).bytes_written);
}

TEST_CASE("predict: the core's state does not change; edges before `from` read the current drive; "
          "before the first reset the slave drives nothing") {
    rig g;
    g.start(10);
    g.write(26, 0x42 << 1);
    g.e.advance_to(160);
    const auto before = g.core.counted().address_matches;
    // With SCL low from cycle 160 the ACK bit's fall reaches the edge detector at 163.
    const auto p = g.core.predict(160, false, true, {}, {100, 160, 162, 163});
    CHECK(p.sda_oe == (std::vector<bool>{true, true, true, false}));
    CHECK(g.oe(160));
    CHECK_EQ(g.core.counted().address_matches, before);
    S::core fresh{D::soc_i2cs0};
    CHECK(fresh.predict(0, true, true, {}, {5}).sda_oe == std::vector<bool>{false});
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
