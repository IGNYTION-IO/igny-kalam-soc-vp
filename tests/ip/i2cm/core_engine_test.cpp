// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-11-27
// Description : I2C master functional core and edge engine tests.
// =============================================================================
// I2C master functional core and the shared edge engine, without SystemC.
// Expected values are typed by hand from Spec v1.2.1 (section 9 I2C master table, I2CM-01 to
// I2CM-08, section 3, MAP-03, MAP-06, KSB-04, RST-01 to RST-03) and Kalam IP contract 3 (K2, R4).
#include "../common/check.hpp"

#include <kalam/ip/engine.hpp>
#include <kalam/ip/i2cm/i2cm_core.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <stdexcept>
#include <string>
#include <vector>

using namespace kalam::ip;
namespace R = kalam::regs;
namespace D = kalam::regs::generated;
namespace M = kalam::ip::i2cm;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr std::uint64_t P = 10; // ticks per clock: edge k is at time 10k

constexpr std::uint32_t CTRL = 0x00, PRESC = 0x04, CMD = 0x08, TXDATA = 0x0C, RXDATA = 0x10,
                        STATUS = 0x14;
constexpr std::uint32_t EN = 1u << 0;
// CMD bits (section 9 table).
constexpr std::uint32_t START = 1u << 0, STOP = 1u << 1, WRITE = 1u << 2, READ = 1u << 3,
                        NACK = 1u << 4;
constexpr std::uint32_t BUSY = 1u << 0, ACK_ERR = 1u << 1, BUS_ACTIVE = 1u << 2; // STATUS bits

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
    M::core core{D::soc_i2cm0};
    engine e;
    explicit rig(scripted_control f = standard_frame())
        : frame(std::move(f)), e("soc.i2cm0", core, frame, faults, obs, P) {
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
    bool ok(std::uint32_t off, std::uint32_t v, std::uint64_t c) {
        return w(off, v, c).outcome == access_outcome::ok;
    }
    // The devices' answer as a view records it: the reply input from the start edge's time.
    void reply(std::uint64_t start_edge, bool ack, std::uint8_t data = 0xFF,
               std::uint32_t stretch = 0) {
        M::reply x;
        x.ack = ack;
        x.data = data;
        x.stretch = stretch;
        e.record_input(M::in_port_reply, start_edge * P, x.pack());
    }
    // (edge, value) of every command record.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> commands() const {
        std::vector<std::pair<std::uint64_t, std::uint32_t>> v;
        for (const auto& rec : obs.records)
            if (rec.port == M::out_port_command) v.emplace_back(rec.edge, rec.value);
        return v;
    }
};

using seq = std::vector<std::pair<std::uint64_t, std::uint32_t>>;

// (edge, value) of every record that the master let go of the bus.
seq releases(const rig& g) {
    seq v;
    for (const auto& rec : g.obs.records)
        if (rec.port == M::out_port_release) v.emplace_back(rec.edge, rec.value);
    return v;
}

// A command record's value, typed field by field.
std::uint32_t cmd_value(M::operation op, std::uint8_t data = 0, bool nack = false) {
    M::command c;
    c.op = op;
    c.data = data;
    c.nack = nack;
    return c.pack();
}
const std::uint32_t S_ = cmd_value(M::operation::start), P_ = cmd_value(M::operation::stop);
std::uint32_t W_(std::uint8_t d) { return cmd_value(M::operation::write, d); }
std::uint32_t R_(bool nack) { return cmd_value(M::operation::read, 0, nack); }

bool refused(const R::bank_desc& desc) {
    try {
        M::core c{desc};
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// The generated I2C master bank with one register changed.
struct altered {
    R::reg_desc regs[6];
    R::bank_desc desc;
    explicit altered(void (*change)(R::reg_desc*)) : desc(D::soc_i2cm0) {
        for (int i = 0; i < 6; ++i) regs[i] = D::soc_i2cm0.registers[i];
        change(regs);
        desc.registers = regs;
    }
};

struct null_sink final : output_sink {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> got;
    void emit(std::uint32_t p, std::uint32_t v) override { got.emplace_back(p, v); }
};

// PRESC = 2 (T = 12 clocks, a quarter is 3, no synchroniser wait) from edge 2 and EN = 1 from
// edge 3.
void fast(rig& g) {
    CHECK(g.ok(PRESC, 2, 1));
    CHECK(g.ok(CTRL, EN, 2));
}

} // namespace

TEST_CASE("Construction: the section 9 I2C master bank is accepted, any other bank refused") {
    CHECK(!refused(D::soc_i2cm0));
    CHECK(refused(D::soc_gpio0));
    CHECK(refused(D::soc_spim0));
    CHECK(refused(D::soc_i2cs0));
    R::bank_desc renamed = D::soc_i2cm0;
    renamed.ip = "spi_master";
    CHECK(refused(renamed));
    R::bank_desc short_bank = D::soc_i2cm0;
    short_bank.count = 5;
    CHECK(refused(short_bank));
    CHECK(refused(altered([](R::reg_desc* r) { r[0].offset = 0x18; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[0].writable_mask = 0x3; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[1].writable_mask = 0xFF; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[1].on_write = R::write_effect::assign_gpio_out; })
                      .desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[2].mode = R::access::rw; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) {
                      r[2].on_write = R::write_effect::ignore_without_read_effect;
                  }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[3].on_write = R::write_effect::assign_if_not_busy; })
                      .desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[3].writable_mask = 0xFFFF; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[4].stored_mask = 0xFFFF; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[4].on_read = R::read_effect::clear_rx_valid; })
                      .desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[5].computed_mask = 0x1; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[5].stored_mask = 0x0; }).desc));
}

TEST_CASE("RST-03, section 3: reset values; CMD reads 0; nothing reaches the bus at power-on") {
    rig g;
    CHECK_EQ(g.rd(CTRL, 1), 0u);
    CHECK_EQ(g.rd(PRESC, 2), 62u);
    CHECK_EQ(g.rd(CMD, 3), 0u);
    CHECK_EQ(g.rd(TXDATA, 4), 0u);
    CHECK_EQ(g.rd(RXDATA, 5), 0u);
    CHECK_EQ(g.rd(STATUS, 6), 0u);
    CHECK(g.obs.records.empty());
    CHECK(g.faults.empty());
}

TEST_CASE("I2CM-01, I2CM-04, I2CM-07: START, WRITE, READ with NACK and STOP; BUSY from the "
          "instruction after CMD until the command ends; 1 T and 9 T; BUS_ACTIVE between START "
          "and STOP") {
    rig g;
    fast(g);
    CHECK(g.ok(CMD, START, 3)); // edge 4 starts; 1 T = 12 clocks, ends at edge 16
    CHECK_EQ(g.rd(STATUS, 4), BUSY | BUS_ACTIVE); // BUS_ACTIVE rises with BUSY
    CHECK_EQ(g.rd(STATUS, 15), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 16), BUS_ACTIVE);
    CHECK(g.ok(TXDATA, 0xA0, 17));
    CHECK(g.ok(CMD, WRITE, 18)); // edge 19 starts; 9 T = 108 clocks, ends at edge 127
    g.reply(19, true);
    CHECK_EQ(g.rd(STATUS, 19), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 126), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 127), BUS_ACTIVE);
    CHECK(g.ok(CMD, READ | NACK, 128)); // edge 129; ends at edge 237
    g.reply(129, false, 0x5C);
    CHECK_EQ(g.rd(RXDATA, 236), 0u);
    CHECK_EQ(g.rd(RXDATA, 237), 0x5Cu);
    CHECK(g.ok(CMD, STOP, 238)); // edge 239; ends at edge 251
    CHECK_EQ(g.rd(STATUS, 250), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 251), 0u);
    CHECK(g.commands() == (seq{{4, S_}, {19, W_(0xA0)}, {129, R_(true)}, {239, P_}}));
    CHECK_EQ(g.core.counted().completed, 4u);
    CHECK_EQ(g.core.counted().busy_cycles, 240u);
    CHECK(g.faults.empty());
}

TEST_CASE("I2CM-07: T = 4 x (PRESC + 1) clocks, from the reset value 62 and up to 4095") {
    {
        rig g;
        CHECK(g.ok(CTRL, EN, 1));
        CHECK(g.ok(CMD, START, 2)); // edge 3; T = 252 clocks
        CHECK_EQ(g.rd(STATUS, 254), BUSY | BUS_ACTIVE);
        CHECK_EQ(g.rd(STATUS, 255), BUS_ACTIVE);
    }
    {
        rig g;
        CHECK(g.ok(PRESC, 0x1FFFF, 1)); // bits above [11:0] ignored
        CHECK_EQ(g.rd(PRESC, 2), 0xFFFu);
        CHECK(g.ok(CTRL, EN, 3));
        CHECK(g.ok(CMD, STOP, 4)); // edge 5; T = 16384 clocks
        CHECK_EQ(g.rd(STATUS, 16388), BUSY);
        CHECK_EQ(g.rd(STATUS, 16389), 0u);
    }
}

TEST_CASE("I2CM-02, I2CM-07: the clocks a slave's stretching adds (as the views convert it) lengthen "
          "every command, each by its own reply") {
    rig g;
    fast(g);
    CHECK(g.ok(CMD, START, 3));  // edge 4; 12 clocks, ends at 16
    g.reply(4, false);
    CHECK_EQ(g.rd(STATUS, 15), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 16), BUS_ACTIVE);
    CHECK(g.ok(CMD, WRITE, 17)); // edge 18; 108 + 5 clocks, ends at edge 131
    g.reply(18, true, 0xFF, 5);
    CHECK_EQ(g.rd(STATUS, 130), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 131), BUS_ACTIVE);
    CHECK(g.ok(CMD, READ, 132)); // edge 133; 108 + 3 clocks, ends at edge 244
    g.reply(133, false, 0x11, 3);
    CHECK_EQ(g.rd(RXDATA, 243), 0u);
    CHECK_EQ(g.rd(RXDATA, 244), 0x11u);
    CHECK(g.ok(CMD, START, 245)); // edge 246; 12 + 7 clocks, ends at edge 265
    g.reply(246, false, 0xFF, 7);
    CHECK_EQ(g.rd(STATUS, 264), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 265), BUS_ACTIVE);
    CHECK(g.ok(CMD, STOP, 266)); // edge 267; 12 + 2 clocks, ends at edge 281
    g.reply(267, false, 0xFF, 2);
    CHECK_EQ(g.rd(STATUS, 280), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 281), 0u);
    CHECK_EQ(g.core.counted().stretch_cycles, 17u);
    CHECK_EQ(g.core.counted().busy_cycles, 12u + 113u + 111u + 19u + 14u);
}

TEST_CASE("I2CM-07: with PRESC < 2 quarter 1 waits (2 - PRESC) clocks in each bit that releases SCL, and "
          "not in the first bit of a command that finds SCL high, after reset or a STOP; with PRESC "
          "= 2 nothing waits; the ACK is still sampled 2 quarters before the end") {
    rig g;
    CHECK(g.ok(PRESC, 0, 1)); // T = 4 clocks, a wait is 2
    CHECK(g.ok(CTRL, EN, 2));
    CHECK(g.ok(CMD, START, 3)); // after reset, SCL high: exactly T. Edge 4, ends at 8
    CHECK_EQ(g.rd(STATUS, 7), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 8), BUS_ACTIVE);
    CHECK(g.ok(CMD, WRITE, 9)); // after START: 9 T + 18 = 54. Edge 10, ends at 64
    g.reply(10, false);
    CHECK_EQ(g.rd(STATUS, 61), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 62), BUSY | ACK_ERR | BUS_ACTIVE); // 2 quarters = 2 clocks early
    CHECK_EQ(g.rd(STATUS, 63), BUSY | ACK_ERR | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 64), ACK_ERR | BUS_ACTIVE);
    CHECK(g.ok(CMD, START, 65)); // repeated START: T + 2. Edge 66, ends at 72
    CHECK_EQ(g.rd(STATUS, 71), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 72), BUS_ACTIVE);
    CHECK(g.ok(CMD, STOP, 73)); // SCL low: T + 2. Edge 74, ends at 80
    CHECK_EQ(g.rd(STATUS, 79), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 80), 0u);
    CHECK(g.ok(CMD, START, 81)); // after a STOP: exactly T. Edge 82, ends at 86
    CHECK_EQ(g.rd(STATUS, 85), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 86), BUS_ACTIVE);
    CHECK(g.ok(CMD, STOP, 87)); // T + 2. Edge 88, ends at 94
    CHECK_EQ(g.rd(STATUS, 93), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 94), 0u);
    CHECK(g.ok(CMD, STOP, 95)); // a STOP with SCL high: T. Edge 96, ends at 100
    CHECK_EQ(g.rd(STATUS, 99), BUSY);
    CHECK_EQ(g.rd(STATUS, 100), 0u);
    CHECK(g.ok(CMD, WRITE, 101)); // SCL high in bit 0 only: 9 T + 16 = 52. Edge 102, ends at 154
    g.reply(102, true);
    CHECK_EQ(g.rd(STATUS, 153), BUSY);
    CHECK_EQ(g.rd(STATUS, 154), 0u);
    CHECK(g.ok(PRESC, 1, 155)); // T = 8 clocks, a wait is 1
    CHECK(g.ok(CMD, START, 156)); // SCL low: T + 1. Edge 157, ends at 166
    CHECK_EQ(g.rd(STATUS, 165), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 166), BUS_ACTIVE);
    CHECK(g.ok(CMD, READ, 167)); // 9 x (8 + 1) = 81. Edge 168, ends at 249
    g.reply(168, false, 0x7E);
    CHECK_EQ(g.rd(RXDATA, 248), 0u);
    CHECK_EQ(g.rd(RXDATA, 249), 0x7Eu);
    CHECK(g.ok(PRESC, 2, 250)); // T = 12 clocks, no wait
    CHECK(g.ok(CMD, STOP, 251)); // edge 252, ends at 264
    CHECK_EQ(g.rd(STATUS, 263), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 264), 0u);
    CHECK_EQ(g.core.counted().busy_cycles,
             4u + 54u + 6u + 6u + 4u + 6u + 4u + 52u + 9u + 81u + 12u);
    CHECK_EQ(g.core.counted().stretch_cycles, 0u);
    CHECK(g.faults.empty());
    CHECK_EQ(M::command_clocks(M::operation::write, 0, false), 54u);
    CHECK_EQ(M::command_clocks(M::operation::write, 0, true), 52u);
    CHECK_EQ(M::command_clocks(M::operation::read, 1, false), 81u);
    CHECK_EQ(M::command_clocks(M::operation::start, 0, true), 4u);
    CHECK_EQ(M::command_clocks(M::operation::stop, 1, false), 9u);
    CHECK_EQ(M::command_clocks(M::operation::start, 2, false), 12u);
    CHECK_EQ(M::command_clocks(M::operation::stop, 62, false), 252u);
    CHECK_EQ(M::command_clocks(M::operation::write, 4095, false), 147456u);
}

TEST_CASE("I2CM-03, I2CM-05: a NACK sets ACK_ERR; a WRITE or READ after it runs; a READ keeps "
          "ACK_ERR, a WRITE loads it from its own ACK; STOP keeps it and the next START clears "
          "it") {
    rig g;
    fast(g);
    CHECK(g.ok(CMD, START, 3)); // edge 4, ends at 16
    CHECK(g.ok(TXDATA, 0x90, 16));
    CHECK(g.ok(CMD, WRITE, 17)); // edge 18, ends at 126; nobody acknowledges
    g.reply(18, false);
    CHECK_EQ(g.rd(STATUS, 126), ACK_ERR | BUS_ACTIVE);
    CHECK(g.ok(CMD, READ, 127)); // runs: edge 128, ends at 236
    g.reply(128, false, 0x4D);
    CHECK_EQ(g.rd(STATUS, 128), BUSY | ACK_ERR | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 236), ACK_ERR | BUS_ACTIVE); // a READ keeps ACK_ERR
    CHECK_EQ(g.rd(RXDATA, 237), 0x4Du);
    CHECK(g.ok(CMD, WRITE, 238)); // runs: edge 239, ends at 347; NACK again
    g.reply(239, false);
    CHECK_EQ(g.rd(STATUS, 347), ACK_ERR | BUS_ACTIVE);
    CHECK(g.ok(CMD, WRITE, 348)); // runs: edge 349, ends at 457; acknowledged
    g.reply(349, true);
    CHECK_EQ(g.rd(STATUS, 450), BUSY | ACK_ERR | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 451), BUSY | BUS_ACTIVE); // the ACK loads 0, 2 quarters before the end
    CHECK_EQ(g.rd(STATUS, 457), BUS_ACTIVE);
    CHECK(g.ok(CMD, WRITE, 458)); // edge 459, ends at 567; NACK
    g.reply(459, false);
    CHECK_EQ(g.rd(STATUS, 567), ACK_ERR | BUS_ACTIVE);
    CHECK(g.ok(CMD, START | STOP, 568)); // not a command (I2CM-05): ignored
    CHECK(g.ok(CMD, STOP, 569));         // edge 570, ends at 582
    CHECK(g.ok(CMD, WRITE, 571));        // BUSY: ignored (I2CM-04)
    CHECK_EQ(g.rd(STATUS, 582), ACK_ERR);
    CHECK(g.ok(CTRL, 0, 583));
    CHECK(g.ok(CMD, WRITE, 584)); // EN = 0: ignored (I2CM-05)
    CHECK(g.ok(CTRL, EN, 585));
    CHECK(g.ok(CMD, START, 586)); // edge 587, ends at 599
    CHECK_EQ(g.rd(STATUS, 587), BUSY | BUS_ACTIVE); // cleared as BUSY rises
    CHECK_EQ(g.rd(STATUS, 599), BUS_ACTIVE);
    CHECK(g.commands() == (seq{{4, S_}, {18, W_(0x90)}, {128, R_(false)}, {239, W_(0x90)},
                               {349, W_(0x90)}, {459, W_(0x90)}, {570, P_}, {587, S_}}));
    CHECK_EQ(g.e.stats().blocked_accesses, 0u);
    CHECK_EQ(g.core.counted().nacked_writes, 3u);
    CHECK_EQ(g.core.counted().completed, 8u);
    CHECK_EQ(g.core.counted().cmd_ignored_illegal, 1u);
    CHECK_EQ(g.core.counted().cmd_ignored_busy, 1u);
    CHECK_EQ(g.core.counted().cmd_ignored_disabled, 1u);
    CHECK(g.faults.empty());
}

TEST_CASE("I2CM-03, I2CM-08: START clears ACK_ERR and sets BUS_ACTIVE on the edge BUSY rises; a "
          "WRITE's NACK sets ACK_ERR on the edge that starts quarter 2 of its ACK bit, 2 x (PRESC "
          "+ 1) clocks before BUSY falls, after its stretch; STOP clears BUS_ACTIVE as BUSY falls") {
    rig g;
    CHECK(g.ok(PRESC, 3, 1)); // T = 16 clocks, a quarter of a bit is 4
    CHECK(g.ok(CTRL, EN, 2));
    CHECK(g.ok(CMD, START, 3)); // edge 4, ends at 20
    CHECK_EQ(g.rd(STATUS, 4), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 19), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 20), BUS_ACTIVE);
    CHECK(g.ok(CMD, WRITE, 21)); // edge 22; 144 + 5 clocks, ends at 171; nobody acknowledges
    g.reply(22, false, 0xFF, 5);
    CHECK_EQ(g.rd(STATUS, 162), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 163), BUSY | ACK_ERR | BUS_ACTIVE); // 8 clocks before the end
    CHECK_EQ(g.rd(STATUS, 170), BUSY | ACK_ERR | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 171), ACK_ERR | BUS_ACTIVE);
    CHECK(g.ok(CMD, STOP, 172)); // edge 173, ends at 189
    g.reply(173, false);
    CHECK_EQ(g.rd(STATUS, 188), BUSY | ACK_ERR | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 189), ACK_ERR);
    CHECK_EQ(g.rd(STATUS, 190), ACK_ERR);
    CHECK(g.ok(CMD, START, 191)); // edge 192, ends at 208
    CHECK_EQ(g.rd(STATUS, 192), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 208), BUS_ACTIVE);
    CHECK_EQ(g.core.counted().nacked_writes, 1u);
    CHECK_EQ(g.core.counted().stretch_cycles, 5u);
    CHECK(g.faults.empty());
}

TEST_CASE("I2CM-05: CMD is ignored while EN = 0, with no or several command bits, or NACK alone; "
          "bits above the fields are ignored") {
    rig g;
    CHECK(g.ok(PRESC, 0, 1));
    CHECK(g.ok(CMD, START, 2)); // EN = 0
    CHECK(g.ok(CTRL, EN, 3));
    std::uint64_t c = 4;
    for (std::uint32_t v : {0x00u, START | STOP, NACK, WRITE | NACK, 0x1Fu, WRITE | READ,
                            START | NACK, 0x20u})
        CHECK(g.ok(CMD, v, c++)); // cycles 4..11
    CHECK_EQ(g.rd(STATUS, 12), 0u);
    CHECK(g.ok(CMD, 0x20u | START, 13)); // START: edge 14, ends at 18
    CHECK_EQ(g.rd(STATUS, 14), BUSY | BUS_ACTIVE);
    CHECK(g.commands() == (seq{{14, S_}}));
    CHECK_EQ(g.core.counted().cmd_ignored_disabled, 1u);
    CHECK_EQ(g.core.counted().cmd_ignored_illegal, 8u);
}

TEST_CASE("I2CM-04, I2CM-06: CMD, CTRL and PRESC writes while BUSY = 1 are ignored, up to the "
          "completion edge; TXDATA is accepted and sampled when the next WRITE starts") {
    rig g;
    fast(g);
    CHECK(g.ok(CMD, START, 3));  // edge 4, ends at 16
    CHECK(g.ok(CMD, STOP, 4));   // ignored
    CHECK(g.ok(PRESC, 5, 5));    // ignored
    CHECK(g.ok(CTRL, 0, 6));     // ignored
    CHECK(g.ok(CMD, WRITE, 15)); // edge 16 is the completion edge: still ignored
    CHECK(g.ok(TXDATA, 0x42, 16));
    CHECK(g.ok(CMD, WRITE, 17)); // edge 18 with T = 12: ends at 126
    g.reply(18, true);
    CHECK(g.ok(TXDATA, 0x43, 19)); // accepted while BUSY
    CHECK_EQ(g.rd(TXDATA, 20), 0x43u);
    CHECK(g.ok(PRESC, 1, 21));   // ignored
    CHECK_EQ(g.rd(STATUS, 125), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 126), BUS_ACTIVE);
    CHECK(g.ok(CMD, WRITE, 127)); // edge 128 sends the new TXDATA
    g.reply(128, true);
    CHECK_EQ(g.rd(PRESC, 129), 2u);
    CHECK_EQ(g.rd(CTRL, 130), EN);
    CHECK(g.commands() == (seq{{4, S_}, {18, W_(0x42)}, {128, W_(0x43)}}));
    CHECK_EQ(g.core.counted().cmd_ignored_busy, 2u);
    CHECK_EQ(g.core.counted().config_ignored_busy, 3u);
}

TEST_CASE("I2CM-01, I2CM-05: a repeated START keeps BUS_ACTIVE; WRITE and STOP run with no START "
          "before them, as every legal command does") {
    rig g;
    fast(g);
    CHECK(g.ok(CMD, WRITE, 3)); // edge 4, ends at 112; BUS_ACTIVE stays 0
    g.reply(4, true);
    CHECK_EQ(g.rd(STATUS, 4), BUSY);
    CHECK_EQ(g.rd(STATUS, 112), 0u);
    CHECK(g.ok(CMD, STOP, 113)); // edge 114, ends at 126
    CHECK_EQ(g.rd(STATUS, 126), 0u);
    CHECK(g.ok(CMD, START, 127)); // edge 128, ends at 140
    CHECK_EQ(g.rd(STATUS, 140), BUS_ACTIVE);
    CHECK(g.ok(CMD, START, 141)); // repeated START: edge 142, ends at 154
    CHECK_EQ(g.rd(STATUS, 142), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 154), BUS_ACTIVE);
    CHECK(g.commands() == (seq{{4, W_(0)}, {114, P_}, {128, S_}, {142, S_}}));
}

TEST_CASE("RST-01, RST-02, R4: reset ends a command and returns every register to its reset "
          "value; a CMD store in the first reset cycle is cancelled; boot_hold resets nothing") {
    // Run from 1; reset in cycles 60..61 (edges 61, 62 reset); run from 62; hold 100..169.
    rig g(frame({{1, RUN}, {60, RST}, {62, RUN}, {100, HOLD}, {170, RUN}}));
    fast(g);
    CHECK(g.ok(CMD, START, 3));  // edge 4, ends at 16
    CHECK(g.ok(TXDATA, 0x77, 17));
    CHECK(g.ok(CMD, WRITE, 40)); // edge 41; would end at 149, cut short by the reset edge 61
    g.reply(41, true);
    CHECK(g.ok(CMD, START, 60)); // first reset cycle: admitted, cancelled at edge 61
    CHECK_EQ(g.rd(STATUS, 62), 0u);
    CHECK_EQ(g.rd(PRESC, 63), 62u);
    CHECK_EQ(g.rd(CTRL, 64), 0u);
    CHECK_EQ(g.rd(TXDATA, 65), 0u);
    CHECK(g.commands() == (seq{{4, S_}, {41, W_(0x77)}}));
    CHECK_EQ(g.core.counted().aborted_by_reset, 1u);
    CHECK_EQ(g.e.stats().reset_cancels, 1u);
    // RST-02: a command started before boot_hold keeps running and completes during it.
    CHECK(g.ok(PRESC, 0, 66));
    CHECK(g.ok(CTRL, EN, 67));
    // The reset released SCL, which the cut WRITE had pulled low: this START finds it high.
    CHECK(g.ok(CMD, START, 90)); // edge 91; PRESC = 0: exactly T = 4 clocks, ends at 95
    CHECK_EQ(g.rd(STATUS, 94), BUSY | BUS_ACTIVE);
    CHECK_EQ(g.rd(STATUS, 95), BUS_ACTIVE);
    CHECK(g.ok(CMD, READ, 98));  // edge 99; 54 clocks, ends at 153, inside the hold
    g.reply(99, false, 0x3D);
    CHECK_EQ(g.rd(STATUS, 171), BUS_ACTIVE);
    CHECK_EQ(g.rd(RXDATA, 172), 0x3Du);
    CHECK(g.faults.empty());
}

TEST_CASE("RST-01: the first edge of a reset lets go of both lines, with one record for the devices: in "
          "a command, and between commands while SCL is held low; none when the bus is idle") {
    rig g(frame({{1, RUN}, {10, RST}, {13, RUN}, {30, RST}, {33, RUN}, {38, RST}, {40, RUN},
                 {60, RST}, {62, RUN}}));
    auto cmd = [&g](std::uint32_t v, std::uint64_t c) { // at PRESC 0
        CHECK(g.ok(PRESC, 0, c));
        CHECK(g.ok(CTRL, EN, c + 1));
        CHECK(g.ok(CMD, v, c + 2));
    };
    CHECK_EQ(g.rd(STATUS, 9), 0u); // resets at edges 1 and 11 (to 13) find an idle bus
    cmd(START, 14);                // edges 17 to 21; then SCL stays low
    CHECK_EQ(g.rd(STATUS, 29), BUS_ACTIVE);
    cmd(STOP, 34);                 // edges 37 to 41, cut short at 39: a STOP ends with SCL high
    cmd(START, 41);                // edges 44 to 48
    CHECK(g.ok(CMD, STOP, 50));    // edges 51 to 57
    CHECK_EQ(g.rd(STATUS, 59), 0u);
    CHECK_EQ(g.rd(STATUS, 63), 0u); // the reset at edge 61 finds an idle bus
    CHECK(releases(g) == (seq{{31, 1}, {39, 1}}));
    CHECK(g.commands() == (seq{{17, S_}, {37, P_}, {44, S_}, {51, P_}}));
    CHECK_EQ(g.core.counted().aborted_by_reset, 1u);
    CHECK(g.faults.empty());
}

TEST_CASE("Section 3, MAP-03, MAP-06: RO writes are ignored; holes succeed; sub-word access is "
          "undefined and starts nothing") {
    rig g;
    fast(g);
    CHECK(g.ok(CMD, START, 3)); // edge 4, ends at 16
    CHECK(g.ok(STATUS, 0, 17));
    CHECK(g.ok(RXDATA, 0x55, 18));
    CHECK_EQ(g.rd(STATUS, 19), BUS_ACTIVE);
    CHECK_EQ(g.rd(RXDATA, 20), 0u);
    const auto hole = g.r(0x18, 21);
    CHECK(hole.outcome == access_outcome::hole);
    CHECK_EQ(hole.rdata, 0u);
    CHECK(g.w(0xFC, 1, 22).outcome == access_outcome::hole);
    CHECK(g.w(CMD, STOP, 23, 1, 0x1).outcome == access_outcome::undefined_subword);
    CHECK(g.w(CMD, STOP, 24, 4, 0x3).outcome == access_outcome::undefined_subword);
    CHECK_EQ(g.rd(STATUS, 25), BUS_ACTIVE);
    CHECK(g.commands() == (seq{{4, S_}}));
}

TEST_CASE("K2: accesses before the first reset edge are refused") {
    rig g(frame({{3, RUN}}));
    CHECK(g.w(CMD, START, 1).outcome == access_outcome::initiator_contract);
    CHECK(g.commands().empty());
}

TEST_CASE("Contract 3: advance_idle(n) equals n steps, through a stretch, the PRESC < 2 wait, the "
          "ACK sample and past a completion") {
    for (std::uint64_t n : {1ull, 5ull, 52ull, 53ull, 54ull, 55ull, 56ull, 80ull}) {
        M::core a{D::soc_i2cm0}, b{D::soc_i2cm0};
        null_sink sa, sb;
        M::reply x;
        x.ack = false;
        x.stretch = 3;
        const std::uint32_t in = x.pack();
        auto start = [&](M::core& c, null_sink& s) {
            c.step(edge_input{1, RST, &in, 1, nullptr, nullptr}, s);
            auto presc = c.registers().plan_write(1, 0, 0, 2);
            c.step(edge_input{2, RUN, &in, 1, &presc, nullptr}, s);
            auto en = c.registers().plan_write(0, EN, 0, 3);
            c.step(edge_input{3, RUN, &in, 1, &en, nullptr}, s);
            auto wr = c.registers().plan_write(2, WRITE, 0, 4);
            c.step(edge_input{4, RUN, &in, 1, &wr, nullptr}, s);
        };
        start(a, sa);
        start(b, sb);
        a.advance_idle(n, RUN, &in);
        for (std::uint64_t i = 0; i < n; ++i)
            b.step(edge_input{5 + i, RUN, &in, 1, nullptr, nullptr}, sb);
        CHECK_EQ(a.busy(), b.busy());
        CHECK_EQ(a.remaining(), b.remaining());
        CHECK_EQ(a.registers().peek(5).value, b.registers().peek(5).value);
        CHECK_EQ(a.counted().busy_cycles, b.counted().busy_cycles);
        CHECK_EQ(a.counted().stretch_cycles, b.counted().stretch_cycles);
        CHECK_EQ(a.counted().completed, b.counted().completed);
        CHECK_EQ(a.counted().nacked_writes, b.counted().nacked_writes);
        CHECK(sa.got == sb.got);
        // PRESC = 0 with SCL high in bit 0: 9 x 4 + 8 x 2 clocks plus a stretch of 3.
        CHECK_EQ(a.busy(), n < 55);
        // The NACK is sampled when 2 quarters (2 clocks) remain, after edge 53 of 55.
        CHECK_EQ((a.registers().peek(5).value & ACK_ERR) != 0, n >= 53);
    }
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
