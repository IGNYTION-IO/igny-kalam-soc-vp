// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-12-01
// Description : SPI slave core and edge engine tests, without SystemC.
// =============================================================================
// SPI slave functional core and the shared edge engine, without SystemC.
// Expected values are typed by hand from Spec v1.2.1 (section 6 boot sequence and SPI slave command
// set, BOOT-01 to BOOT-05, MEM-02; section 8 SPI slave table, SPIS-01 to SPIS-07, SPIS-09; TOP-03;
// section 3; MAP-03; MAP-06; RST-01 to RST-03), the SPI master's clock (SPIM-01, SPIM-06) and Kalam IP
// contract 3 (K2). A pin change driven in cycle c is acted on at edge c + 3 (SPIS-02, SPIS-09).
//
// The host here runs at clk / 8 (4 clocks per half period) unless a case says otherwise, so a
// byte starting on edge f has its SCLK toggles on f + 4, f + 8, ..., f + 64, and the next byte
// starts on f + 64.
#include "../common/check.hpp"

#include <kalam/ip/engine.hpp>
#include <kalam/ip/spis/spis_core.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace kalam::ip;
namespace R = kalam::regs;
namespace D = kalam::regs::generated;
namespace S = kalam::ip::spis;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr std::uint64_t P = 10; // ticks per clock: edge k is at time 10k

constexpr std::uint32_t MBOX0 = 0x00, MBOX1 = 0x04, MBOX2 = 0x08, MBOX3 = 0x0C, MBOX5 = 0x14, MBOX6 = 0x18, MBOX7 = 0x1C,
                        MBOX14 = 0x38, MBOX15 = 0x3C, CFG = 0x40, STATUS = 0x44;
constexpr std::uint32_t HW = 1u << 0, SELECTED = 1u << 1; // STATUS bits
constexpr std::uint64_t BYTE = 64;                         // clocks per byte at clk / 8

struct observer final : engine_observer {
    std::vector<output_record> records;
    std::vector<std::string> infos, errors;
    void deliver(const output_record& r) override { records.push_back(r); }
    void diagnostic(severity s, const char* code, const std::string&) override {
        (s == severity::info ? infos : errors).emplace_back(code);
    }
};

// The instruction memory as READ_IMEM sees it: word i is 0xC0DE0000 + i.
struct fake_imem final : S::imem_reader {
    mutable std::vector<std::pair<std::uint8_t, std::uint64_t>> reads;
    std::uint32_t imem_word(std::uint8_t index, std::uint64_t edge) const override {
        reads.emplace_back(index, edge);
        return 0xC0DE0000u + index;
    }
    std::uint32_t peek_word(std::uint8_t index) const override { return 0xC0DE0000u + index; }
};

// What the slave reports about the host's commands.
struct fake_monitor final : S::host_monitor {
    struct entry {
        std::uint8_t command, index; // index: 0 for an overlong transaction
        std::uint64_t edge;
        bool operator==(const entry& o) const {
            return command == o.command && index == o.index && edge == o.edge;
        }
    };
    std::vector<entry> indexes, overlong;
    void mailbox_index_undefined(std::uint8_t c, std::uint8_t i, std::uint64_t edge) override {
        indexes.push_back({c, i, edge});
    }
    void transaction_overlong(std::uint8_t c, std::uint64_t edge) override {
        overlong.push_back({c, 0, edge});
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
    fake_imem imem;
    fake_monitor monitor;
    S::core core{D::soc_spis0};
    engine e;
    S::pins p; // the host's drive: deselected, SCLK and MOSI low
    std::map<std::uint64_t, bool> line; // MISO as the host sees it after each traced edge
    explicit rig(scripted_control f = standard_frame())
        : frame(std::move(f)), e("soc.spis0", core, frame, faults, obs, P) {
        core.connect_imem(imem);
        core.connect_monitor(monitor);
        drive(0, p);
        e.power_on();
    }
    // The host drives these levels from cycle `edge` on.
    void drive(std::uint64_t edge, const S::pins& to) {
        e.record_input(S::in_port_sclk, edge * P, to.sclk);
        e.record_input(S::in_port_mosi, edge * P, to.mosi);
        e.record_input(S::in_port_cs_n, edge * P, to.cs_n);
        p = to;
    }
    void select(std::uint64_t c) { drive(c, {p.sclk, p.mosi, false}); }
    void deselect(std::uint64_t c) { drive(c, {p.sclk, p.mosi, true}); }
    void idle_level(std::uint64_t c, bool sclk) { drive(c, {sclk, p.mosi, p.cs_n}); }
    // One byte from edge `f`, its drive from master_schedule (tested below), recorded only.
    S::schedule send(std::uint64_t f, std::uint8_t mosi, std::uint8_t mode = 0,
                     std::uint32_t half = 4) {
        const auto s = S::master_schedule(mosi, (mode & 2) != 0, (mode & 1) != 0, half, f, p);
        for (const auto& d : s.drives) drive(d.edge, d.level);
        return s;
    }
    // Step one edge at a time to `c`, keeping the MISO the host sees.
    void trace_to(std::uint64_t c) {
        for (std::uint64_t k = e.applied() + 1; k <= c; ++k) {
            e.advance_to(k);
            line[k] = core.bus_logic().active && core.bus_logic().miso;
        }
    }
    // A byte's drive up to (not including) edge `cut`: the host stops mid-byte.
    void send_until(std::uint64_t f, std::uint8_t mosi, std::uint64_t cut) {
        const auto s = S::master_schedule(mosi, false, false, 4, f, p);
        for (const auto& d : s.drives)
            if (d.edge < cut) drive(d.edge, d.level);
    }
    // One byte from edge `f`, and the byte the host reads at its 8 samples.
    std::uint8_t xfer(std::uint64_t f, std::uint8_t mosi, std::uint8_t mode = 0,
                      std::uint32_t half = 4) {
        const auto s = send(f, mosi, mode, half);
        std::uint8_t v = 0;
        for (unsigned b = 0; b < 8; ++b) {
            trace_to(s.samples[b]);
            if (line[s.samples[b]]) v = std::uint8_t(v | (0x80u >> b));
        }
        return v;
    }
    // Bytes back to back from edge `f`, which moves past them.
    std::vector<std::uint8_t> bytes(std::uint64_t& f, const std::vector<std::uint8_t>& out,
                                    std::uint8_t mode = 0) {
        std::vector<std::uint8_t> in;
        for (const auto b : out) {
            in.push_back(xfer(f, b, mode));
            f += BYTE;
        }
        return in;
    }
    // Whether MISO stayed 0 through edges a..b (all traced).
    bool quiet(std::uint64_t a, std::uint64_t b) {
        for (std::uint64_t k = a; k <= b; ++k)
            if (line.count(k) == 0 || line[k]) return false;
        return true;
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
    bool oe(std::uint64_t c) {
        e.advance_to(c);
        return core.miso_oe();
    }
    const S::counts& counted(std::uint64_t c) {
        e.advance_to(c);
        return core.counted();
    }
};

// The bytes of a word, least-significant first (section 6).
std::vector<std::uint8_t> le(std::uint32_t w) {
    return {std::uint8_t(w), std::uint8_t(w >> 8), std::uint8_t(w >> 16), std::uint8_t(w >> 24)};
}
std::vector<std::uint8_t> cat(std::vector<std::vector<std::uint8_t>> parts) {
    std::vector<std::uint8_t> out;
    for (const auto& x : parts) out.insert(out.end(), x.begin(), x.end());
    return out;
}

bool refused(const R::bank_desc& desc) {
    try {
        S::core c{desc};
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// The generated SPI slave bank with one register changed.
struct altered {
    R::reg_desc regs[18];
    R::bank_desc desc;
    explicit altered(void (*change)(R::reg_desc*)) : desc(D::soc_spis0) {
        for (int i = 0; i < 18; ++i) regs[i] = D::soc_spis0.registers[i];
        change(regs);
        desc.registers = regs;
    }
};

struct null_sink final : output_sink {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> got;
    void emit(std::uint32_t p, std::uint32_t v) override { got.emplace_back(p, v); }
};

bool same(const std::vector<S::line_drive>& a, const std::vector<S::line_drive>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].edge != b[i].edge || !(a[i].level == b[i].level)) return false;
    return true;
}

using bytes_t = std::vector<std::uint8_t>;

// Element `i` of a result, or an empty one past its end: a result that is too short then fails its
// check, and the cases after it still run.
template <class V>
typename V::value_type item(const V& v, std::size_t i) {
    return i < v.size() ? typename V::value_type(v[i]) : typename V::value_type{};
}

} // namespace

TEST_CASE("Construction: the section 8 SPI slave bank is accepted, any other bank refused") {
    CHECK(!refused(D::soc_spis0));
    CHECK(refused(D::soc_i2cs0));
    R::bank_desc other_kind = D::soc_spis0; // the slave's own table under another IP's name
    other_kind.ip = "spi_master";
    CHECK(refused(other_kind));
    CHECK(refused(altered([](R::reg_desc* r) { r[3].offset = 0x0D; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[15].writable_mask = 0xFFFF; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) {
                      r[5].on_write = R::write_effect::assign_cfg_applied_on_next_chip_select_falling_edge_force_mode_zero_under_boot_hold;
                  }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[16].writable_mask = 0x1; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[16].offset = 0x48; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[17].w1c_mask = 0; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[17].computed_mask = 0; }).desc));
    CHECK(refused(altered([](R::reg_desc* r) { r[17].on_read = R::read_effect::latch_high; }).desc));
}

TEST_CASE("SPIM-01, SPIM-06: the host's drive for a byte in each mode; samples read the cycle "
          "before the toggle") {
    const S::pins sel{false, false, false};
    // Mode 0, 0xA5 = 1010 0101: bit 7 from edge 10, the next bit at each trailing toggle.
    auto m0 = S::master_schedule(0xA5, false, false, 4, 10, sel);
    CHECK(same(m0.drives, {{10, {false, true, false}}, {14, {true, true, false}},
                           {18, {false, false, false}}, {22, {true, false, false}},
                           {26, {false, true, false}}, {30, {true, true, false}},
                           {34, {false, false, false}}, {38, {true, false, false}},
                           {42, {false, false, false}}, {46, {true, false, false}},
                           {50, {false, true, false}}, {54, {true, true, false}},
                           {58, {false, false, false}}, {62, {true, false, false}},
                           {66, {false, true, false}}, {70, {true, true, false}},
                           {74, {false, true, false}}}));
    CHECK(m0.samples == (std::vector<std::uint64_t>{13, 21, 29, 37, 45, 53, 61, 69}));
    CHECK_EQ(m0.end, 74u);
    // Mode 1: each bit from its leading toggle; samples on the trailing toggles.
    auto m1 = S::master_schedule(0xA5, false, true, 4, 10, sel);
    CHECK_EQ(m1.drives.size(), 16u);
    CHECK((item(m1.drives, 0).edge == 14 && item(m1.drives, 0).level == S::pins{true, true, false}));
    CHECK((item(m1.drives, 1).edge == 18 && item(m1.drives, 1).level == S::pins{false, true, false}));
    CHECK((item(m1.drives, 2).edge == 22 && item(m1.drives, 2).level == S::pins{true, false, false}));
    CHECK(m1.samples == (std::vector<std::uint64_t>{17, 25, 33, 41, 49, 57, 65, 73}));
    // Mode 2: SCLK idles high; the leading toggle falls.
    auto m2 = S::master_schedule(0x80, true, false, 4, 10, {true, false, false});
    CHECK((item(m2.drives, 0).edge == 10 && item(m2.drives, 0).level == S::pins{true, true, false}));
    CHECK((item(m2.drives, 1).edge == 14 && item(m2.drives, 1).level == S::pins{false, true, false}));
    CHECK((item(m2.drives, 2).edge == 18 && item(m2.drives, 2).level == S::pins{true, false, false}));
    CHECK_EQ(item(m2.samples, 0), 13u);
    // Mode 3 at half 5: toggles every 5 clocks.
    auto m3 = S::master_schedule(0x01, true, true, 5, 0, {true, false, false});
    CHECK_EQ(m3.end, 80u);
    CHECK_EQ(item(m3.samples, 7), 79u);
    CHECK((item(m3.drives, m3.drives.size() - 1).edge == 80 &&
           item(m3.drives, m3.drives.size() - 1).level == S::pins{true, true, false}));
    bool threw = false;
    try {
        S::master_schedule(0, false, false, 0, 0, sel);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE("RST-03, section 3: reset values; the slave drives nothing after reset") {
    rig g;
    for (std::uint32_t off = MBOX0; off <= MBOX15; off += 4) CHECK_EQ(g.rd(off, 2 + off), 0u);
    CHECK_EQ(g.rd(CFG, 70), 0u);
    CHECK_EQ(g.rd(STATUS, 71), 0u);
    CHECK(!g.oe(72));
    CHECK(!g.core.bus_logic().miso);
    CHECK(g.obs.records.empty());
    CHECK(g.faults.empty());
}

TEST_CASE("SPIS-02, TOP-03: spis_miso_oe is 1 from the third rising edge after spis_cs_n falls "
          "to the third after it rises; SELECTED follows the synchronised spis_cs_n") {
    rig g;
    g.select(10);
    CHECK_EQ(g.rd(STATUS, 11), 0u);
    CHECK_EQ(g.rd(STATUS, 12), SELECTED);
    CHECK(!g.oe(12));
    CHECK(g.oe(13));
    CHECK_EQ(g.counted(13).selections, 1u);
    g.deselect(30);
    CHECK_EQ(g.rd(STATUS, 31), SELECTED);
    CHECK_EQ(g.rd(STATUS, 32), 0u);
    CHECK(g.oe(32));
    CHECK(!g.oe(33));
    CHECK_EQ(g.counted(33).deselections, 1u);
    CHECK(g.faults.empty());
}

TEST_CASE("TOP-03: MOSI passes the same synchroniser as SCLK, so a sample takes MOSI as the host "
          "drove it in the cycle of the SCLK edge, not the cycle after") {
    rig g;
    g.select(10);
    // READ_ID (0x9F) in mode 0 from edge 40. Its bit 7 (1) is on MOSI from cycle 40 and SCLK
    // rises in cycle 44; the host drops MOSI one cycle later, in cycle 45, before bit 6 (0).
    const auto s = S::master_schedule(0x9F, false, false, 4, 40, g.p);
    for (const auto& d : s.drives) {
        g.drive(d.edge, d.level);
        if (d.edge == 44) g.drive(45, {d.level.sclk, false, d.level.cs_n});
    }
    g.e.advance_to(40 + BYTE + 3);
    CHECK_EQ(g.core.bus_logic().cmd, 0x9Fu);
    CHECK_EQ(g.core.counted().read_id, 1u);
    CHECK_EQ(g.core.counted().unknown_commands, 0u);
    CHECK(g.faults.empty());
}

TEST_CASE("Section 6, BOOT-05: READ_ID sends 4B 53 4F 43 in bytes 2 to 5; MISO is 0 through the "
          "command and dummy bytes and after") {
    rig g;
    g.select(10);
    std::uint64_t f = 20;
    CHECK(g.bytes(f, {0x9F, 0, 0, 0, 0, 0, 0}) == (bytes_t{0, 0, 0x4B, 0x53, 0x4F, 0x43, 0}));
    // Byte 2's first bit reaches MISO on the edge that acts on byte 1's last toggle: 84 + 64 + 3.
    CHECK(g.quiet(13, 150));
    CHECK_EQ(g.counted(f).read_id, 1u);
    CHECK_EQ(g.core.counted().bytes_received, 7u);
    CHECK(g.faults.empty());
}

TEST_CASE("Section 6, SPIS-07: WRITE_MBOX writes each word on the sample that completes it, sets "
          "HOST_WROTE, auto-increments and wraps 15 to 0; READ_MBOX reads from byte 3") {
    rig g;
    g.select(10);
    std::uint64_t f = 20;
    g.bytes(f, cat({{0x10, 14}, {0x44, 0x33, 0x22}}));
    CHECK(g.xfer(f, 0x11) == 0); // the word's last byte, 340: its last sample acts at 403
    f += BYTE;
    CHECK_EQ(g.rd(STATUS, 401), SELECTED);
    CHECK_EQ(g.rd(MBOX14, 402), 0u);
    CHECK_EQ(g.rd(STATUS, 403), SELECTED | HW); // on the word's edge
    CHECK_EQ(g.rd(MBOX14, 404), 0x11223344u);
    CHECK(g.bytes(f, cat({le(0x88776655), le(0xCCBBAA99)})) == bytes_t(8, 0)); // BOOT-05
    g.deselect(f + 8);
    CHECK_EQ(g.rd(MBOX15, f + 20), 0x88776655u);
    CHECK_EQ(g.rd(MBOX0, f + 21), 0xCCBBAA99u);
    CHECK_EQ(g.rd(MBOX1, f + 22), 0u);
    CHECK_EQ(g.core.counted().mbox_words_written, 3u);
    CHECK_EQ(g.core.counted().write_mbox, 1u);
    // READ_MBOX from register 15: its word, then register 0's.
    g.select(1000);
    f = 1010;
    CHECK(g.bytes(f, bytes_t{0x11, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0}) ==
          (bytes_t{0, 0, 0, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC}));
    CHECK(g.quiet(1013, 1010 + 3 * BYTE + 2)); // command, register and dummy bytes
    // A word is captured before its first byte: the last byte captures register 1's.
    CHECK_EQ(g.counted(f + 10).mbox_words_read, 3u);
    CHECK_EQ(g.core.counted().read_mbox, 1u);
    CHECK(g.faults.empty());
}

TEST_CASE("Section 6, MEM-02, BOOT-03: WRITE_IMEM under boot_hold sends each word to the boot "
          "port on the edge its last sample acts; the 8-bit index wraps 255 to 0") {
    rig g(frame({{1, HOLD}}));
    g.select(10);
    std::uint64_t f = 20;
    // Recorded only: the engine must find the word edges by itself (next_output_edge).
    for (const auto b : cat({{0x02, 0xFF}, le(0xDEADBEEF), le(0x01020304), {0x77, 0x66}})) {
        g.send(f, b);
        f += BYTE;
    }
    g.deselect(f);
    g.e.advance_to(f + 20);
    const std::vector<output_record> want{{403, S::out_port_imem_index, 0xFF, 1},
                                          {403, S::out_port_imem_word, 0xDEADBEEF, 1},
                                          {659, S::out_port_imem_index, 0x00, 1},
                                          {659, S::out_port_imem_word, 0x01020304, 1}};
    CHECK(g.obs.records == want);
    const auto& c = g.core.counted();
    CHECK_EQ(c.write_imem, 1u);
    CHECK_EQ(c.imem_words_written, 2u);
    CHECK_EQ(c.discarded_words, 1u); // BOOT-02: the third word's two bytes
    CHECK(g.faults.empty());
}

TEST_CASE("Section 6, MEM-02: WRITE_IMEM is ignored unless boot_hold = 1") {
    rig g;
    g.select(10);
    std::uint64_t f = 20;
    CHECK(g.bytes(f, cat({{0x02, 0x00}, le(0x12345678)})) == bytes_t(6, 0));
    g.deselect(f);
    g.e.advance_to(f + 20);
    CHECK(g.obs.records.empty());
    CHECK_EQ(g.core.counted().imem_words_ignored, 1u);
    CHECK_EQ(g.core.counted().imem_words_written, 0u);
    CHECK_EQ(g.rd(STATUS, f + 21), 0u); // HOST_WROTE is for the mailbox only
    CHECK(g.faults.empty());
}

TEST_CASE("Section 6: READ_IMEM under boot_hold reads a whole word before its first byte and "
          "sends it from byte 3; without boot_hold it sends 0 and reads nothing") {
    rig g(frame({{1, HOLD}}));
    g.select(10);
    std::uint64_t f = 20;
    CHECK(g.bytes(f, bytes_t{0x03, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0}) ==
          (bytes_t{0, 0, 0, 0x10, 0x00, 0xDE, 0xC0, 0x11, 0x00, 0xDE, 0xC0}));
    // Captured on the edges that complete the dummy byte (148 + 63) and data byte 3 (404 + 63).
    CHECK(g.imem.reads == (std::vector<std::pair<std::uint8_t, std::uint64_t>>{{0x10, 211},
                                                                                {0x11, 467}}));
    CHECK_EQ(g.core.counted().imem_words_read, 2u);
    rig h;
    h.select(10);
    f = 20;
    CHECK(h.bytes(f, bytes_t{0x03, 0x10, 0, 0, 0, 0, 0}) == bytes_t(7, 0));
    CHECK(h.imem.reads.empty());
    CHECK(g.faults.empty() && h.faults.empty());
}

TEST_CASE("BOOT-01: an unknown command is ignored until spis_cs_n rises, with MISO 0") {
    rig g;
    g.select(10);
    std::uint64_t f = 20;
    CHECK(g.bytes(f, {0x55, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}) == bytes_t(7, 0));
    CHECK(g.quiet(13, f - 5)); // through the last sample
    g.deselect(f);
    CHECK_EQ(g.counted(f + 4).unknown_commands, 1u);
    CHECK_EQ(g.rd(MBOX3, f + 5), 0u);
    CHECK_EQ(g.rd(STATUS, f + 6), 0u);
    CHECK(g.obs.records.empty());
    // The next transaction runs normally.
    g.select(f + 10);
    std::uint64_t f2 = f + 20;
    CHECK(g.bytes(f2, {0x9F, 0, 0}) == (bytes_t{0, 0, 0x4B}));
    CHECK(g.faults.empty());
}

TEST_CASE("Section 6: WRITE_MBOX naming a register above 15 is reported once, on the edge that "
          "receives the register byte, and writes nothing until spis_cs_n rises") {
    for (const std::uint8_t bad : {std::uint8_t(16), std::uint8_t(0x80), std::uint8_t(0xFF)}) {
        rig g;
        for (std::uint32_t off = MBOX0; off <= MBOX15; off += 4)
            CHECK(g.ok(off, 0xA0000000u + off, 2 + off / 4));
        g.select(30);
        std::uint64_t f = 40;
        CHECK(g.bytes(f, cat({{0x10, bad}, le(0xDEADBEEF), le(0xFEEDFACE), {0x01}})) ==
              bytes_t(11, 0));
        CHECK(g.quiet(33, f - 5));
        g.deselect(f);
        // The register byte starts on 104; its last sample toggles on 164 and acts on 167.
        CHECK(g.monitor.indexes == (std::vector<fake_monitor::entry>{{0x10, bad, 167}}));
        for (std::uint32_t off = MBOX0; off <= MBOX15; off += 4)
            CHECK_EQ(g.rd(off, f + 10 + off / 4), 0xA0000000u + off);
        CHECK_EQ(g.rd(STATUS, f + 30), 0u); // HOST_WROTE stays clear
        const auto& c = g.core.counted();
        CHECK_EQ(c.write_mbox, 1u);
        CHECK_EQ(c.mbox_words_written, 0u);
        CHECK_EQ(c.discarded_words, 0u); // refused, not cut short (BOOT-02)
        CHECK_EQ(c.undefined_indexes, 1u);
        // The next transaction starts clean, and register 15 is inside the range.
        g.select(f + 40);
        std::uint64_t f2 = f + 50;
        g.bytes(f2, cat({{0x10, 15}, le(0x0F0F0F0F)}));
        g.deselect(f2);
        CHECK_EQ(g.rd(MBOX15, f2 + 10), 0x0F0F0F0Fu);
        CHECK_EQ(g.rd(STATUS, f2 + 11), HW);
        CHECK_EQ(g.core.counted().undefined_indexes, 1u);
        CHECK(g.faults.empty());
    }
}

TEST_CASE("Section 6: READ_MBOX naming a register above 15 is reported once and sends 0: no "
          "mailbox register is read") {
    for (const std::uint8_t bad : {std::uint8_t(16), std::uint8_t(0x1F), std::uint8_t(0xF0)}) {
        rig g;
        for (std::uint32_t off = MBOX0; off <= MBOX15; off += 4)
            CHECK(g.ok(off, 0xFFFFFFFFu, 2 + off / 4));
        g.select(30);
        std::uint64_t f = 40;
        CHECK(g.bytes(f, {0x11, bad, 0, 0, 0, 0, 0, 0, 0}) == bytes_t(9, 0));
        CHECK(g.quiet(33, f - 5)); // through the last sample
        g.deselect(f);
        CHECK(g.monitor.indexes == (std::vector<fake_monitor::entry>{{0x11, bad, 167}}));
        CHECK_EQ(g.counted(f + 10).mbox_words_read, 0u);
        CHECK_EQ(g.core.counted().read_mbox, 1u);
        CHECK_EQ(g.core.counted().undefined_indexes, 1u);
        for (const auto& l : g.core.loads()) CHECK(!l.mailbox && l.byte == 0);
        g.select(f + 20);
        std::uint64_t f2 = f + 30;
        CHECK(g.bytes(f2, {0x11, 15, 0, 0}) == (bytes_t{0, 0, 0, 0xFF}));
        CHECK_EQ(g.monitor.indexes.size(), 1u);
        CHECK(g.faults.empty());
    }
}

TEST_CASE("Section 6: a word index above 15 is valid for WRITE_IMEM and READ_IMEM, and any byte is "
          "valid after another command") {
    rig g(frame({{1, HOLD}}));
    std::uint64_t f = 0;
    for (const auto& t : {bytes_t{0x02, 0x10, 1, 2, 3, 4}, bytes_t{0x03, 0xFF, 0, 0},
                          bytes_t{0x9F, 0xFF, 0}, bytes_t{0x55, 0xFF}}) {
        g.select(f + 10);
        f += 20;
        g.bytes(f, t);
        g.deselect(f);
    }
    CHECK(g.monitor.indexes.empty());
    CHECK_EQ(g.counted(f + 10).undefined_indexes, 0u);
    CHECK_EQ(g.core.counted().imem_words_written, 1u);
    CHECK_EQ(g.core.counted().imem_words_read, 1u);
}

TEST_CASE("A transaction longer than 65,535 bytes is reported once, on the edge that receives byte "
          "65,536; from that byte nothing is written and MISO is 0; words completed before stay") {
    // The writes run at one clock per half period, to keep the test short: the slave still takes
    // every SCLK edge, and only MISO, not read here, would reach the host late (SPIS-01). Byte k
    // starts on edge 20 + 16k and its last sample acts 18 edges later. The words of a write
    // command are bytes 2..5, 6..9, ...: the last one inside the limit is bytes 65,530 to 65,533.
    const std::uint64_t last_word = 20 + 16 * 65533ull + 18, byte_65536 = 20 + 16 * 65535ull + 18;
    auto run = [](rig& g, const bytes_t& head, std::uint8_t fill, std::uint32_t total) {
        g.select(10);
        std::uint64_t f = 20;
        for (std::uint32_t k = 0; k < total; ++k) {
            g.send(f, k < head.size() ? head[k] : fill, 0, 1);
            // Keeps the recorded drive short; the last bytes stay ahead of the engine.
            if (k % 16 == 0 && k < 65000) g.e.advance_to(f);
            f += 16;
        }
        return f;
    };
    // WRITE_MBOX: one word changes at the last whole word, none after it.
    {
        rig g;
        const auto f = run(g, {0x10, 0}, 0xE7, 65546);
        g.e.advance_to(last_word - 1);
        const auto words = g.core.counted().mbox_words_written;
        CHECK_EQ(words, 16382u); // (65,534 - 2) / 4, less the word about to land
        CHECK_EQ(g.counted(last_word).mbox_words_written, words + 1);
        CHECK(g.ok(STATUS, HW, last_word + 2));
        g.e.advance_to(byte_65536 - 1);
        CHECK(g.monitor.overlong.empty());
        CHECK_EQ(g.core.counted().overlong_transactions, 0u);
        g.e.advance_to(byte_65536);
        CHECK(g.monitor.overlong == (std::vector<fake_monitor::entry>{{0x10, 0, byte_65536}}));
        g.deselect(f);
        g.e.advance_to(f + 10);
        CHECK_EQ(g.core.counted().mbox_words_written, words + 1);
        CHECK_EQ(g.rd(STATUS, f + 11), 0u); // HOST_WROTE, cleared above, is not set again
        CHECK_EQ(g.rd(MBOX0, f + 12), 0xE7E7E7E7u);
        CHECK_EQ(g.core.counted().overlong_transactions, 1u);
        CHECK_EQ(g.core.counted().bytes_received, 65546u);
        CHECK_EQ(g.core.counted().discarded_words, 0u);
        // The next transaction starts clean.
        g.select(f + 20);
        std::uint64_t f2 = f + 30;
        g.bytes(f2, cat({{0x10, 1}, le(0x12345678)}));
        g.deselect(f2);
        CHECK_EQ(g.rd(MBOX1, f2 + 10), 0x12345678u);
        CHECK_EQ(g.monitor.overlong.size(), 1u);
        CHECK(g.faults.empty());
    }
    // Exactly 65,535 bytes is inside the limit. Its last byte starts a word that the deselect cuts
    // short (BOOT-02).
    {
        rig g;
        const auto f = run(g, {0x10, 0}, 0xE7, 65535);
        g.deselect(f);
        g.e.advance_to(f + 10);
        CHECK(g.monitor.overlong.empty());
        CHECK_EQ(g.core.counted().mbox_words_written, 16383u);
        CHECK_EQ(g.core.counted().discarded_words, 1u);
    }
    // WRITE_IMEM: the boot port sees no word past the limit.
    {
        rig g(frame({{1, HOLD}}));
        const auto f = run(g, {0x02, 0}, 0x3C, 65546);
        g.deselect(f);
        g.e.advance_to(f + 10);
        CHECK_EQ(g.obs.records.size(), 2u * 16383u);
        CHECK_EQ(item(g.obs.records, 2 * 16383 - 1).edge, last_word);
        CHECK(g.monitor.overlong == (std::vector<fake_monitor::entry>{{0x02, 0, byte_65536}}));
    }
    // READ_MBOX: byte 65,535 carries data; byte 65,536 and every later one is 0.
    {
        rig g;
        for (std::uint32_t off = MBOX0; off <= MBOX15; off += 4) CHECK(g.ok(off, ~0u, 2 + off / 4));
        g.select(30);
        std::uint64_t f = 40;
        for (std::uint32_t k = 0; k < 65534; ++k) {
            g.send(f, k == 0 ? 0x11 : 0, 0, 1);
            if (k % 16 == 0) g.e.advance_to(f);
            f += 16;
        }
        f += 8; // the host now slows to clk / 8 and reads MISO
        g.e.advance_to(f);
        const std::uint64_t byte_65535 = f;
        CHECK(g.bytes(f, {0, 0, 0, 0, 0, 0, 0}) == (bytes_t{0xFF, 0, 0, 0, 0, 0, 0}));
        CHECK(g.monitor.overlong ==
              (std::vector<fake_monitor::entry>{{0x11, 0, byte_65535 + BYTE + 63}}));
        CHECK_EQ(g.core.counted().mbox_words_read, 16383u); // none captured for byte 65,536
        CHECK(g.faults.empty());
    }
}

TEST_CASE("BOOT-02: spis_cs_n rising mid-word writes no partial word") {
    rig g;
    g.select(10);
    std::uint64_t f = 20;
    g.bytes(f, {0x10, 3, 0xAA, 0xBB});
    g.deselect(f);
    CHECK_EQ(g.rd(MBOX3, f + 10), 0u);
    CHECK_EQ(g.core.counted().discarded_words, 1u);
    CHECK_EQ(g.rd(STATUS, f + 11), 0u);
    // Cut after 3 bits of a word's first byte.
    g.select(f + 20);
    std::uint64_t f2 = f + 30;
    g.bytes(f2, {0x10, 3});
    g.send_until(f2, 0xFF, f2 + 24); // three sampling toggles sent; SCLK left high
    g.deselect(f2 + 24);
    CHECK_EQ(g.rd(MBOX3, f2 + 40), 0u);
    CHECK_EQ(g.core.counted().discarded_words, 2u);
    // A transaction that stops at a word boundary discards nothing.
    g.idle_level(f2 + 90, false);
    g.select(f2 + 100);
    std::uint64_t f3 = f2 + 110;
    g.bytes(f3, cat({{0x10, 3}, le(0x0BADF00D)}));
    g.deselect(f3);
    CHECK_EQ(g.rd(MBOX3, f3 + 10), 0x0BADF00Du);
    CHECK_EQ(g.core.counted().discarded_words, 2u);
    CHECK(g.faults.empty());
}

TEST_CASE("SPIS-03, SPIS-07: on the same edge the host's write wins over the core's, and setting "
          "HOST_WROTE wins over clearing it") {
    rig g;
    g.select(10);
    std::uint64_t f = 20;
    for (const auto b : cat({{0x10, 2}, le(0x22222222), le(0x33333333)})) {
        g.send(f, b); // MBOX2 written on edge 403, MBOX3 on edge 659
        f += BYTE;
    }
    CHECK(g.ok(MBOX2, 0x11, 402)); // the core's store, also on edge 403
    CHECK_EQ(g.rd(MBOX2, 403), 0x22222222u);
    CHECK_EQ(g.counted(403).host_write_wins, 1u);
    CHECK(g.ok(STATUS, HW, 410)); // W1C on edge 411
    CHECK_EQ(g.rd(STATUS, 411), SELECTED);
    CHECK(g.ok(STATUS, HW, 658)); // the clear on edge 659 loses
    CHECK_EQ(g.rd(STATUS, 659), SELECTED | HW);
    CHECK_EQ(g.rd(MBOX3, 660), 0x33333333u);
    CHECK_EQ(g.counted(660).host_wrote_set_wins, 1u);
    CHECK(g.ok(MBOX2, 0x44, 670)); // without a host write the core's store lands (edge 671)
    CHECK_EQ(g.rd(MBOX2, 671), 0x44u);
    CHECK(g.ok(STATUS, HW, 672));
    CHECK_EQ(g.rd(STATUS, 673), SELECTED);
    CHECK(g.faults.empty());
}

TEST_CASE("SPIS-05: a CFG write while selected takes effect at the next spis_cs_n fall; a store "
          "on the fall's own edge is taken") {
    rig g;
    g.select(10);
    // Mode 1, written on edge 31 while selected. Mode 1 samples on the falling SCLK edge, so a
    // slave that took it now would misread the mode 0 bytes. (Mode 3 would not show it: modes 0
    // and 3 sample and shift on the same SCLK edges and differ only in the idle level.)
    CHECK(g.ok(CFG, 1, 30));
    std::uint64_t f = 40;
    g.bytes(f, cat({{0x10, 1}, le(0xA1B2C3D4)})); // still mode 0
    g.deselect(f);
    CHECK_EQ(g.rd(MBOX1, f + 10), 0xA1B2C3D4u);
    CHECK_EQ(g.rd(CFG, f + 11), 1u);
    CHECK_EQ(g.rd(STATUS, f + 12) & HW, HW);
    g.select(f + 20);
    std::uint64_t f2 = f + 30;
    CHECK(g.bytes(f2, {0x11, 1, 0, 0, 0, 0, 0}, 1) == (bytes_t{0, 0, 0, 0xD4, 0xC3, 0xB2, 0xA1}));
    CHECK_EQ(g.core.bus_logic().mode, 1u);
    // The store on the fall's edge: spis_cs_n falls in cycle 1 and is acted on at edge 4; CFG = 1
    // stored at cycle 3 lands on edge 4.
    rig h;
    h.select(1);
    CHECK(h.ok(CFG, 1, 3));
    h.e.advance_to(4);
    CHECK_EQ(h.core.bus_logic().mode, 1u);
    rig k;
    k.select(1);
    CHECK(k.ok(CFG, 1, 4)); // edge 5: one too late
    k.e.advance_to(5);
    CHECK_EQ(k.core.bus_logic().mode, 0u);
    CHECK(g.faults.empty() && h.faults.empty() && k.faults.empty());
}

TEST_CASE("SPIS-09: spis_miso changes on the edge that acts on each shift edge, 3 edges after the "
          "host's SCLK change, in each of the four modes") {
    // READ_ID from cycle 20 at half period 4: byte 2, 0x4B = 0100 1011, starts in cycle 148 and the
    // host's SCLK changes in cycles 152, 156 ... 212. Modes 0 and 2 shift on every second change
    // (the first is a sample), modes 1 and 3 on the first and then every second.
    using changes_t = std::vector<std::pair<std::uint64_t, bool>>;
    const changes_t cpha0{{159, true}, {167, false}, {183, true}, {191, false}, {199, true},
                          {215, false}}; // 215: the last change of byte 2 sets byte 3's bit 7
    const changes_t cpha1{{163, true}, {171, false}, {187, true}, {195, false}, {203, true}};
    for (std::uint8_t mode = 0; mode < 4; ++mode) {
        rig g;
        CHECK(g.ok(CFG, mode, 2));
        g.idle_level(5, (mode & 2) != 0);
        g.select(10);
        g.send(20, 0x9F, mode);
        g.send(84, 0x00, mode);
        g.send(148, 0x00, mode);
        changes_t seen;
        bool level = false;
        for (std::uint64_t k = 3; k <= 230; ++k) {
            g.e.advance_to(k);
            if (g.core.bus_logic().miso == level) continue;
            level = !level;
            seen.push_back({k, level});
        }
        CHECK(seen == ((mode & 1) != 0 ? cpha1 : cpha0));
        CHECK(g.faults.empty());
    }
}

TEST_CASE("SPIS-09: spis_miso is set to 0 on the edge that acts on spis_cs_n rising, and is 0 on the "
          "edge that acts on the next fall and through the command byte, in each of the four modes") {
    for (std::uint8_t mode = 0; mode < 4; ++mode) {
        rig g;
        CHECK(g.ok(CFG, mode, 2));
        CHECK(g.ok(MBOX0, 0xFFFFFFFF, 3));
        CHECK(g.ok(MBOX1, 0xFFFFFFFF, 4)); // modes 0 and 2 already send its first bit at the end
        g.idle_level(5, (mode & 2) != 0);
        g.select(10);
        std::uint64_t f = 20;
        CHECK(g.bytes(f, {0x11, 0, 0, 0, 0, 0, 0}, mode) ==
              (bytes_t{0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF})); // to cycle 468
        g.deselect(480);
        g.e.advance_to(482);
        CHECK(g.core.bus_logic().miso);
        g.e.advance_to(483);
        CHECK(!g.core.bus_logic().miso);
        g.select(500);
        g.send(510, 0xFF, mode); // an unknown command: to cycle 574
        bool zero = true;
        for (std::uint64_t k = 484; k <= 580; ++k) {
            g.e.advance_to(k);
            zero = zero && !g.core.bus_logic().miso;
        }
        CHECK(zero);
        CHECK_EQ(g.core.counted().selections, 2u);
        CHECK(g.faults.empty());
    }
}

TEST_CASE("SPIS-09: a mailbox word is written and HOST_WROTE set on the edge that acts on the word's "
          "last sampling SCLK edge, in each of the four modes") {
    for (std::uint8_t mode = 0; mode < 4; ++mode) {
        // The word's last byte starts in cycle 340. Its last sample is the 15th SCLK change (cycle
        // 400) in modes 0 and 2, and the 16th (404) in modes 1 and 3.
        const std::uint64_t written = (mode & 1) != 0 ? 407 : 403;
        for (const std::uint32_t reg : {MBOX2, STATUS}) {
            rig g;
            CHECK(g.ok(CFG, mode, 2));
            g.idle_level(5, (mode & 2) != 0);
            g.select(10);
            std::uint64_t f = 20;
            for (const auto b : cat({{0x10, 2}, le(0xA1B2C3D4)})) {
                g.send(f, b, mode);
                f += BYTE;
            }
            const bool status = reg == STATUS;
            CHECK_EQ(g.rd(reg, written - 1), status ? SELECTED : 0u);
            CHECK_EQ(g.rd(reg, written), status ? (SELECTED | HW) : 0xA1B2C3D4u);
            CHECK(g.faults.empty());
        }
    }
}

TEST_CASE("Section 8 HOST_WROTE, MEM-02, SPIS-09: a WRITE_IMEM word leaves HOST_WROTE as it is, 0 or "
          "1, on the edge that acts on the word's last sampling SCLK edge and on every edge after it, "
          "written under boot_hold or ignored without it") {
    for (const bool held : {true, false}) {
        rig g(frame({{1, held ? HOLD : RUN}}));
        // One transaction of one word from cycle `c`. `before` and `after`: HOST_WROTE up to the
        // edge that acts on the word's last sample, and from that edge on. Read on every edge with
        // the debug read, as the CPU is held in reset while boot_hold = 1.
        auto word = [&](std::uint64_t c, std::uint8_t command, std::uint32_t value, bool before,
                        bool after) {
            g.select(c);
            std::uint64_t f = c + 10;
            for (const auto b : cat({{command, 0x03}, le(value)})) {
                g.send(f, b);
                f += BYTE;
            }
            g.deselect(f);
            const std::uint64_t acts = c + 10 + 5 * BYTE + 63; // the sixth byte's last sample
            unsigned wrong = 0;
            for (std::uint64_t k = c; k < c + 450; ++k) {
                const auto got = g.e.debug_read(STATUS, 4, 0xF, k);
                wrong += !got.transferred || (got.value & HW) != (k < acts ? before : after);
            }
            CHECK_EQ(wrong, 0u);
            return acts;
        };
        const auto first = word(10, 0x02, 0x12345678, false, false);
        word(510, 0x10, 0x0BADF00D, false, true); // a mailbox word sets it, on its own edge
        const auto second = word(1010, 0x02, 0x9ABCDEF0, true, true);
        const std::vector<output_record> both{{first, S::out_port_imem_index, 3, 1},
                                              {first, S::out_port_imem_word, 0x12345678, 1},
                                              {second, S::out_port_imem_index, 3, 1},
                                              {second, S::out_port_imem_word, 0x9ABCDEF0, 1}};
        CHECK(g.obs.records == (held ? both : std::vector<output_record>{}));
        CHECK_EQ(g.core.counted().imem_words_written, held ? 2u : 0u);
        CHECK_EQ(g.core.counted().imem_words_ignored, held ? 0u : 2u);
        CHECK_EQ(g.core.counted().mbox_words_written, 1u);
        CHECK(g.faults.empty());
    }
}

TEST_CASE("SPIS-09, SPIS-06: the mode taken at a select is 0 if boot_hold = 1 on the edge that acts "
          "on the fall, else CFG") {
    // spis_cs_n falls in cycle 30 and is acted on at edge 33, which uses boot_hold of cycle 32.
    for (const auto& [release, mode] : {std::pair<std::uint64_t, unsigned>{33, 0u}, {32, 3u}}) {
        rig g(frame({{1, RUN}, {20, HOLD}, {release, RUN}}));
        CHECK(g.ok(CFG, 3, 2));
        g.select(30);
        g.e.advance_to(33);
        CHECK(g.core.miso_oe());
        CHECK_EQ(unsigned(g.core.bus_logic().mode), mode);
        CHECK_EQ(g.core.counted().mode_forced, mode == 0 ? 1u : 0u);
        CHECK(g.faults.empty());
    }
}

TEST_CASE("Provisional, not named by SPIS-09: READ_MBOX captures a word on the edge that receives the "
          "byte before its first byte, a core store on that edge included") {
    for (std::uint8_t mode = 0; mode < 4; ++mode) {
        // The dummy byte starts in cycle 148. Its last sample acts at edge 211 in modes 0 and 2, and
        // at edge 215 in modes 1 and 3.
        const std::uint64_t edge = (mode & 1) != 0 ? 215 : 211;
        for (const bool on_edge : {true, false}) {
            rig g;
            CHECK(g.ok(CFG, mode, 2));
            CHECK(g.ok(MBOX2, 0x44332211, 3));
            g.idle_level(5, (mode & 2) != 0);
            g.select(10);
            g.send(20, 0x11, mode);
            g.send(84, 2, mode);
            g.send(148, 0, mode);
            // A core store in cycle c lands on edge c + 1: the capture edge, or one later.
            CHECK(g.ok(MBOX2, 0x88776655, on_edge ? edge - 1 : edge));
            bytes_t got;
            std::vector<S::schedule> data;
            for (unsigned k = 0; k < 4; ++k) data.push_back(g.send(212 + k * BYTE, 0, mode));
            for (const auto& s : data) {
                std::uint8_t v = 0;
                for (const auto c : s.samples) {
                    g.trace_to(c);
                    v = std::uint8_t((v << 1) | (g.line.count(c) != 0 && g.line[c] ? 1 : 0));
                }
                got.push_back(v);
            }
            CHECK(got == (on_edge ? bytes_t{0x55, 0x66, 0x77, 0x88} : bytes_t{0x11, 0x22, 0x33, 0x44}));
            CHECK_EQ(g.rd(MBOX2, 480), 0x88776655u);
            CHECK(g.faults.empty());
        }
    }
}

TEST_CASE("Provisional, not named by SPIS-09: when spis_cs_n and spis_sclk changes are acted on at one "
          "edge, the spis_cs_n change is taken and the spis_sclk change has no effect") {
    // spis_cs_n rises with the word's last sampling edge, in cycle 400: the word is cut short.
    // One cycle later, the word is written first.
    for (const bool together : {true, false}) {
        rig g;
        g.select(10);
        std::uint64_t f = 20;
        for (const auto b : cat({{0x10, 2}, {0xD4, 0xC3, 0xB2}})) {
            g.send(f, b);
            f += BYTE;
        }
        g.send_until(f, 0xA1, 400); // the last byte, from cycle 340, up to its last sample
        if (together) {
            g.drive(400, {true, g.p.mosi, true});
        } else {
            g.drive(400, {true, g.p.mosi, false});
            g.deselect(401);
        }
        CHECK_EQ(g.rd(MBOX2, 410), together ? 0u : 0xA1B2C3D4u);
        CHECK_EQ(g.rd(STATUS, 411), together ? 0u : HW);
        CHECK_EQ(g.core.counted().discarded_words, together ? 1u : 0u);
        CHECK_EQ(g.core.counted().deselections, 1u);
        CHECK(g.faults.empty());
    }
    // spis_cs_n falls with a rising SCLK edge, a sample in mode 0: no bit is taken. One cycle
    // later, one is.
    for (const bool together : {true, false}) {
        rig g;
        if (together) {
            g.drive(10, {true, true, false});
        } else {
            g.drive(10, {false, true, false});
            g.drive(11, {true, true, false});
        }
        g.e.advance_to(20);
        CHECK(g.core.miso_oe());
        CHECK_EQ(unsigned(g.core.bus_logic().bitcnt), together ? 0u : 1u);
        CHECK(g.faults.empty());
    }
}

TEST_CASE("SPIS-06, RST-02: while boot_hold = 1 the slave uses mode 0 whatever CFG holds; CFG "
          "keeps its value") {
    rig g(frame({{1, RUN}, {20, HOLD}, {400, RUN}})); // no core access while held
    CHECK(g.ok(CFG, 3, 2));
    g.select(30);
    std::uint64_t f = 40;
    CHECK(g.bytes(f, {0x9F, 0, 0, 0}) == (bytes_t{0, 0, 0x4B, 0x53}));
    CHECK_EQ(g.core.bus_logic().mode, 0u);
    CHECK_EQ(g.core.counted().mode_forced, 1u);
    CHECK_EQ(g.rd(CFG, 410), 3u);
    CHECK(g.faults.empty());
}

TEST_CASE("SPIS-01, SPIS-04: a mailbox word written and read back in each of the four modes") {
    for (std::uint8_t mode = 0; mode < 4; ++mode) {
        rig g;
        CHECK(g.ok(CFG, mode, 2));
        g.idle_level(5, (mode & 2) != 0);
        g.select(10);
        std::uint64_t f = 20;
        const std::uint32_t word = 0x5A0F3C00u | mode;
        CHECK(g.bytes(f, cat({{0x10, 5}, le(word)}), mode) == bytes_t(6, 0));
        g.deselect(f + 8);
        CHECK_EQ(g.rd(MBOX5, f + 12), word);
        g.select(f + 20);
        std::uint64_t f2 = f + 30;
        const auto back = g.bytes(f2, {0x11, 5, 0, 0, 0, 0, 0}, mode);
        CHECK(back == cat({{0, 0, 0}, le(word)}));
        g.deselect(f2 + 8);
        g.select(f2 + 20);
        std::uint64_t f3 = f2 + 30;
        CHECK(g.bytes(f3, {0x9F, 0, 0, 0, 0, 0}, mode) == (bytes_t{0, 0, 0x4B, 0x53, 0x4F, 0x43}));
        CHECK_EQ(g.core.counted().selections, 3u);
        CHECK(g.faults.empty());
    }
}

TEST_CASE("BOOT-05: MISO is 0 through a command byte that follows a read cut short with the next "
          "byte set to send") {
    rig g;
    g.select(10);
    std::uint64_t f = 20;
    g.bytes(f, cat({{0x10, 0}, le(0xFFFFFFFF)}));
    g.deselect(f + 8);
    g.select(f + 20);
    f += 30;
    CHECK(g.bytes(f, {0x11, 0, 0, 0}) == (bytes_t{0, 0, 0, 0xFF}));
    g.trace_to(f + 3);
    CHECK(g.line[f + 3]); // byte 1 of the word is set to send when the host deselects
    g.deselect(f + 8);
    g.select(f + 20);
    const std::uint64_t cmd = f + 30;
    std::uint64_t f2 = cmd;
    CHECK(g.bytes(f2, {0x9F, 0, 0}) == (bytes_t{0, 0, 0x4B}));
    CHECK(g.quiet(f + 11, cmd + 2 * BYTE + 2)); // deselect, command and dummy bytes
    CHECK(g.faults.empty());
}

TEST_CASE("RST-01: reset ends a transaction and returns every register and flop to its reset "
          "value; a host still selecting is selected again after it") {
    rig g(frame({{1, RUN}, {500, RST}, {502, RUN}}));
    g.select(10);
    std::uint64_t f = 20;
    for (const auto b : cat({{0x10, 0}, le(0x12345678), {0x01, 0x02}})) { // to 532: through reset
        g.send(f, b);
        f += BYTE;
    }
    CHECK_EQ(g.rd(MBOX0, 450), 0x12345678u);
    CHECK(g.ok(CFG, 2, 460));
    CHECK_EQ(g.rd(STATUS, 500), SELECTED | HW);
    // Reset in cycles 500..501 (edges 501, 502 reset).
    CHECK_EQ(g.rd(STATUS, 502), 0u);
    CHECK(!g.core.miso_oe());
    CHECK_EQ(g.rd(MBOX0, 503), 0u);
    CHECK_EQ(g.rd(CFG, 504), 0u);
    CHECK_EQ(g.rd(STATUS, 505), SELECTED); // spis_cs_n still low: c2 after edge 504
    CHECK(g.oe(505));                      // and a new transaction from edge 505
    CHECK_EQ(g.core.counted().discarded_words, 0u);
    CHECK(g.faults.empty());
}

TEST_CASE("Section 3, MAP-03, MAP-06: RO bits ignore writes; CFG keeps two bits; holes succeed; "
          "sub-word access is undefined and stores nothing") {
    rig g;
    CHECK(g.ok(STATUS, SELECTED | HW, 2));
    CHECK_EQ(g.rd(STATUS, 3), 0u);
    CHECK(g.ok(CFG, 0xFF, 4));
    CHECK_EQ(g.rd(CFG, 5), 3u);
    CHECK(g.ok(MBOX3, 0xFFFFFFFF, 6));
    CHECK_EQ(g.rd(MBOX3, 7), 0xFFFFFFFFu);
    const auto hole = g.r(0x48, 8);
    CHECK(hole.outcome == access_outcome::hole);
    CHECK_EQ(hole.rdata, 0u);
    CHECK(g.w(0xFC, 1, 9).outcome == access_outcome::hole);
    CHECK(g.w(MBOX0, 0x55, 10, 1, 0x1).outcome == access_outcome::undefined_subword);
    CHECK_EQ(g.rd(MBOX0, 11), 0u);
}

TEST_CASE("K2: accesses before the first reset edge are refused") {
    rig g(frame({{3, RUN}}));
    CHECK(g.w(MBOX0, 1, 1).outcome == access_outcome::initiator_contract);
}

TEST_CASE("Contract 3: next_output_edge names every next edge from six bits into a WRITE_IMEM "
          "word's last byte until the word completes, and nothing before or after") {
    rig g(frame({{1, HOLD}}));
    g.select(10);
    std::uint64_t f = 20;
    for (const auto b : cat({{0x02, 0x00}, le(0xCAFEF00D)})) {
        g.send(f, b);
        f += BYTE;
    }
    // The last byte's samples toggle on 340 + 4, + 12, ..., + 60 and act 3 edges later: the
    // sixth on 387, the eighth (the word) on 403.
    g.e.advance_to(339);
    CHECK(!g.core.next_output_edge(339));
    g.e.advance_to(386);
    CHECK(!g.core.next_output_edge(386));
    g.e.advance_to(387);
    CHECK(g.core.next_output_edge(387) == std::optional<std::uint64_t>(388));
    g.e.advance_to(402);
    CHECK(g.core.next_output_edge(402) == std::optional<std::uint64_t>(403));
    CHECK(g.obs.records.empty());
    g.e.advance_to(403);
    CHECK_EQ(g.obs.records.size(), 2u);
    CHECK(!g.core.next_output_edge(403));
    CHECK(g.faults.empty());
}

TEST_CASE("Contract 3: advance_idle(n) equals n steps through whole transactions, and refuses to "
          "pass a boot port write") {
    // Held from cycle 5 to 1989; core accesses before and after.
    rig g(frame({{1, RUN}, {5, HOLD}, {1990, RUN}})), h(frame({{1, RUN}, {5, HOLD}, {1990, RUN}}));
    for (rig* r : {&g, &h}) {
        CHECK(r->ok(MBOX7, 0x7777, 2));
        r->select(10);
        std::uint64_t f = 20;
        for (const auto b : cat({{0x02, 0x40}, le(0x0A0B0C0D), le(0x01010101)})) {
            r->send(f, b);
            f += BYTE;
        }
        r->deselect(f + 8);
        r->select(f + 20);
        f += 30;
        for (const auto b : cat({{0x10, 6}, le(0x60606060), le(0x70707070), {0x11, 0x22}})) {
            r->send(f, b);
            f += BYTE;
        }
        r->deselect(f + 8);
    }
    for (std::uint64_t c = 2; c <= 2000; ++c) h.e.advance_to(c);
    g.e.advance_to(2000);
    CHECK(g.obs.records == h.obs.records);
    CHECK_EQ(g.obs.records.size(), 4u);
    std::uint64_t cyc = 2001;
    for (std::uint32_t off : {MBOX6, MBOX7, STATUS, CFG}) {
        CHECK_EQ(g.rd(off, cyc), h.rd(off, cyc));
        ++cyc;
    }
    CHECK_EQ(g.rd(MBOX7, cyc), 0x70707070u);
    CHECK_EQ(g.core.counted().bytes_received, h.core.counted().bytes_received);
    CHECK_EQ(g.core.counted().discarded_words, 1u);
    CHECK(g.faults.empty() && h.faults.empty());
    // Driven straight: a word's last sample under advance_idle has no sink to go to.
    S::core c{D::soc_spis0};
    null_sink s;
    const std::uint32_t idle[3] = {0, 0, 1};
    c.step(edge_input{1, RST, idle, 3, nullptr, nullptr}, s);
    std::uint64_t k = 2;
    auto pins_for = [](const S::pins& p, std::uint32_t* v) {
        v[0] = p.sclk;
        v[1] = p.mosi;
        v[2] = p.cs_n;
    };
    std::uint32_t in[3];
    S::pins now{false, false, false};
    pins_for(now, in);
    std::vector<S::line_drive> all;
    std::uint64_t f = 10;
    S::pins at = now;
    for (const auto b : cat({{0x02, 0x00}, le(0x5)})) {
        const auto sch = S::master_schedule(b, false, false, 4, f, at);
        all.insert(all.end(), sch.drives.begin(), sch.drives.end());
        at = sch.drives.back().level;
        f += BYTE;
    }
    // Step each edge through the last sample's toggle (f - 4), which is then 3 edges from acting.
    for (const auto& d : all) {
        if (d.edge > f - 4) break;
        for (; k <= d.edge; ++k) c.step(edge_input{k, HOLD, in, 3, nullptr, nullptr}, s);
        now = d.level;
        pins_for(now, in);
    }
    CHECK(s.got.empty());
    bool threw = false;
    try {
        c.advance_idle(10, HOLD, in);
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE("Contract 3: advance_idle(n) leaves every flop as n steps do, MOSI's synchroniser "
          "included") {
    S::core a{D::soc_spis0}, b{D::soc_spis0};
    null_sink s;
    const std::uint32_t idle[3] = {0, 0, 1}, mosi[3] = {0, 1, 1}; // MOSI rises, nothing else
    for (S::core* c : {&a, &b}) c->step(edge_input{1, RST, idle, 3, nullptr, nullptr}, s);
    a.advance_idle(5, RUN, mosi);
    for (std::uint64_t k = 2; k <= 6; ++k) b.step(edge_input{k, RUN, mosi, 3, nullptr, nullptr}, s);
    CHECK(b.bus_logic().m1 && b.bus_logic().m2);
    CHECK_EQ(a.bus_logic().m1, b.bus_logic().m1);
    CHECK_EQ(a.bus_logic().m2, b.bus_logic().m2);
    CHECK(s.got.empty());
}

TEST_CASE("Contract 3: a reset of several cycles leaves every later edge its own number; the MISO "
          "record gives the level of each cycle") {
    // Edges 1 to 5 reset, then again 301 to 340.
    rig g(frame({{5, HOLD}, {300, RST}, {340, HOLD}}));
    auto read_imem = [&g](std::uint64_t select) {
        g.select(select);
        std::uint64_t f = select + 10;
        for (const std::uint8_t b : {0x03, 0x10, 0x00, 0x00}) {
            g.send(f, b);
            f += BYTE;
        }
        g.deselect(f);
        return select + 10;
    };
    const auto first = read_imem(10), second = read_imem(400);
    CHECK_EQ(first, 20u);
    g.e.advance_to(800); // in one call: no core access gives the core an edge number
    // The word is captured at the end of the dummy byte: f + 128 + 63.
    CHECK(g.imem.reads == (std::vector<std::pair<std::uint8_t, std::uint64_t>>{
                              {0x10, first + 191}, {0x10, second + 191}}));
    // Data byte 0x10 of the first read, interrupted by nothing: bit 4 alone is 1. It is shifted
    // out on the trailing toggle before its sample: on MISO from edge f + 192 + 24 + 3.
    const std::uint64_t d = first + 192;
    CHECK(g.core.miso_in(0) == std::optional<bool>(false));
    CHECK(g.core.miso_in(d + 26) == std::optional<bool>(false));
    CHECK(g.core.miso_in(d + 27) == std::optional<bool>(true));
    CHECK(g.core.miso_in(d + 34) == std::optional<bool>(true));
    CHECK(g.core.miso_in(d + 35) == std::optional<bool>(false));
    CHECK(g.core.miso_in(second + 192 + 27) == std::optional<bool>(true));
    CHECK(g.faults.empty());
}

TEST_CASE("The MISO record: a level older than the changes kept is unknown, not 0") {
    rig g;
    for (std::uint32_t off = MBOX0; off <= MBOX15; off += 4)
        CHECK(g.ok(off, 0x55555555, 2 + off / 4));
    g.select(30);
    std::uint64_t f = 40;
    for (unsigned k = 0; k < 40; ++k) { // 37 data bytes of alternating bits: over 64 changes
        g.send(f, k == 0 ? 0x11 : 0);
        f += BYTE;
    }
    g.e.advance_to(f);
    CHECK(!g.core.miso_in(100));
    CHECK(g.core.miso_in(f).has_value());
}

TEST_CASE("predict: follows the published controls: a reset ends the reply on its edge, and "
          "boot_hold is the one each edge uses; unpublished controls are taken to stay") {
    // READ_ID's first data byte (0x4B = 0100 1011) from edge 148. Samples at 151, 159, ..., 207.
    auto ask = [](std::uint64_t reset_from, std::uint64_t horizon, bool through_frame) {
        auto f = frame({{1, RUN}});
        if (reset_from) {
            f.set_from(reset_from, RST);
            f.set_from(reset_from + 2, RUN);
        }
        f.publish_through(horizon);
        rig g(std::move(f));
        g.select(10);
        std::uint64_t at = 20;
        for (const std::uint8_t b : {0x9F, 0x00}) {
            g.send(at, b);
            at += BYTE;
        }
        g.e.advance_to(at);
        const auto s = S::master_schedule(0, false, false, 4, at, g.p);
        const auto p = g.core.predict(at, g.p, s.drives, s.samples,
                                      through_frame ? &g.frame : nullptr);
        std::uint8_t v = 0;
        for (unsigned b = 0; b < 8; ++b)
            if (item(p.miso, b)) v = std::uint8_t(v | (0x80u >> b));
        return v;
    };
    const std::uint64_t far = 100000;
    CHECK_EQ(unsigned(ask(0, far, true)), 0x4Bu);
    CHECK_EQ(unsigned(ask(149, far, true)), 0x00u); // edge 150, before the first sample
    // Bit 4's sample reads cycle 183: a reset on edge 183 clears it, one on edge 184 does not.
    CHECK_EQ(unsigned(ask(182, far, true)), 0x40u);
    CHECK_EQ(unsigned(ask(183, far, true)), 0x48u);
    CHECK_EQ(unsigned(ask(207, far, true)), 0x4Bu); // edge 208, after the last sample
    CHECK_EQ(unsigned(ask(182, 160, true)), 0x4Bu); // not published yet
    CHECK_EQ(unsigned(ask(182, far, false)), 0x4Bu); // no controls given

    // READ_IMEM: the word is captured on edge 211, which uses boot_hold of cycle 210.
    auto word = [](std::uint64_t release) {
        rig g(frame({{1, HOLD}, {release, RUN}}));
        g.select(10);
        std::uint64_t at = 20;
        std::vector<S::line_drive> all;
        for (const std::uint8_t b : {0x03, 0x01, 0x00}) {
            if (b != 0x00) g.send(at, b);
            at += BYTE;
        }
        g.e.advance_to(148);
        S::pins p = g.p;
        std::vector<std::uint64_t> samples;
        for (std::uint64_t f : {148u, 212u}) {
            const auto s = S::master_schedule(0, false, false, 4, f, p);
            all.insert(all.end(), s.drives.begin(), s.drives.end());
            p = s.drives.back().level;
            samples = s.samples;
        }
        const auto got = g.core.predict(148, g.p, all, samples, &g.frame);
        CHECK_EQ(got.miso.size(), 8u);
        return item(got.miso, 7); // word 0xC0DE0001, byte 0, bit 0
    };
    CHECK(word(211));
    CHECK(!word(210));

    // A reset returns the registers too: a READ_MBOX the host sends after it, still selecting, reads 0.
    rig m(frame({{1, RUN}, {100, RST}, {102, RUN}}));
    CHECK(m.ok(MBOX0, 0xFFFFFFFF, 2));
    CHECK(m.ok(CFG, 1, 3));
    m.select(10);
    m.e.advance_to(90);
    std::vector<S::line_drive> all;
    S::pins line = m.p;
    std::vector<std::uint64_t> samples;
    std::uint64_t at = 120;
    for (const std::uint8_t b : {0x11, 0x00, 0x00, 0x00}) {
        const auto t = S::master_schedule(b, false, false, 4, at, line);
        all.insert(all.end(), t.drives.begin(), t.drives.end());
        line = t.drives.empty() ? line : t.drives.back().level;
        samples = t.samples;
        at += BYTE;
    }
    const auto cleared = m.core.predict(90, m.p, all, samples, &m.frame);
    CHECK(cleared.miso == std::vector<bool>(8, false));
    CHECK_EQ(cleared.loads.size(), 4u); // selected again, in mode 0: every byte received
    CHECK(item(cleared.loads, 2).mailbox && item(cleared.loads, 2).byte == 0);

    // Reset in force when the published controls end: taken to stay.
    auto f = frame({{1, RUN}, {95, RST}});
    f.publish_through(100);
    rig q(std::move(f));
    q.select(10);
    q.e.advance_to(101);
    const auto u = S::master_schedule(0x9F, false, false, 4, 101, q.p);
    CHECK(q.core.predict(101, q.p, u.drives, u.samples, &q.frame).loads.empty());

    // A chip held in reset for good: the prediction ends, with nothing driven.
    rig h(frame({{1, RUN}, {100, RST}}));
    h.select(10);
    h.e.advance_to(90);
    const auto s = S::master_schedule(0x9F, false, false, 4, 90, h.p);
    const auto p = h.core.predict(90, h.p, s.drives, s.samples, &h.frame);
    CHECK(p.miso == std::vector<bool>(8, false));
    CHECK(p.loads.empty());
}

TEST_CASE("predict: matches the edges the core then runs; the core's state does not change; "
          "before the first reset the slave drives nothing") {
    rig g;
    g.select(10);
    g.e.advance_to(19);
    const S::pins at = g.p;
    std::vector<S::line_drive> all;
    std::vector<std::uint64_t> samples;
    S::pins p = at;
    std::uint64_t f = 20;
    for (const std::uint8_t b : {0x9F, 0x00, 0x00}) {
        const auto s = S::master_schedule(b, false, false, 4, f, p);
        all.insert(all.end(), s.drives.begin(), s.drives.end());
        samples = s.samples; // the third byte's
        p = s.drives.back().level;
        f += BYTE;
    }
    samples.insert(samples.begin(), 15); // before any SCLK edge
    const auto before = g.core.counted().bytes_received;
    const auto pred = g.core.predict(19, at, all, samples);
    CHECK_EQ(g.core.counted().bytes_received, before);
    CHECK_EQ(g.e.applied(), 19u);
    // 0x4B = 0100 1011 in wire order.
    CHECK(pred.miso ==
          (std::vector<bool>{false, false, true, false, false, true, false, true, true}));
    // Set at each byte's last sample, the third byte's too: the prediction runs until the drive
    // has passed the synchroniser.
    CHECK_EQ(pred.loads.size(), 3u);
    CHECK(item(pred.loads, 1).edge == 147 && item(pred.loads, 1).byte == 0x4B &&
          !item(pred.loads, 1).mailbox);
    CHECK(item(pred.loads, 2).edge == 211 && item(pred.loads, 2).byte == 0x53);
    f = 20;
    CHECK(g.bytes(f, {0x9F, 0, 0}) == (bytes_t{0, 0, 0x4B}));
    S::core fresh{D::soc_spis0};
    CHECK(fresh.predict(0, at, {}, {5}).miso == std::vector<bool>{false});
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
