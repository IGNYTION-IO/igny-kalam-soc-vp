// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-11-26
// Description : Memory functional cores with the shared edge engine.
// =============================================================================
// Memory functional cores and the shared edge engine, without SystemC.
// Expected values are typed by hand from Spec v1.2.1 (section 3, MAP-01, MAP-05, MEM-01, MEM-03,
// MEM-04, KSB-01, KSB-02, RST-02) and Kalam IP contract 3 (C1.4, C1.6, K2, R6, R8 c, f and g).
//
// Timeline used throughout: ctrl(0) asserts reset, so edge 1 is the reset edge; a value read in
// cycle c is the state after edge c.
#include "../common/check.hpp"

#include <kalam/ip/engine.hpp>
#include <kalam/ip/memory/memory_core.hpp>

#include <stdexcept>
#include <string>
#include <vector>

using namespace kalam::ip;
using namespace kalam::ip::memory;
namespace R = kalam::regs;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr ctrl_state HOLD_RST{false, true, false}; // reset asserted while boot_hold is held
constexpr std::uint64_t P = 10;

struct observer final : engine_observer {
    std::vector<std::string> infos, errors;
    void deliver(const output_record&) override { errors.emplace_back("record"); }
    void diagnostic(severity s, const char* code, const std::string&) override {
        (s == severity::info ? infos : errors).emplace_back(code);
    }
};

// ctrl(0) = reset, then each (cycle, state) change in order.
scripted_control frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST);
    for (const auto& [c, s] : changes) f.set_from(c, s);
    return f;
}

template <typename Core>
struct rig {
    scripted_control frame;
    sticky_fault_sink faults;
    observer obs;
    Core core;
    engine e;
    rig(scripted_control f, std::uint32_t bytes)
        : frame(std::move(f)), core(bytes), e("soc.mem", core, frame, faults, obs, P) {
        e.power_on();
    }
    access_result rd(std::uint32_t off, unsigned len, std::uint64_t c) {
        return e.access(R::op::read, off, len, std::uint8_t((1u << len) - 1), 0, c);
    }
    access_result wr(std::uint32_t off, unsigned len, std::uint32_t v, std::uint64_t c,
                     std::uint8_t en = 0) {
        if (!en) en = std::uint8_t((1u << len) - 1);
        return e.access(R::op::write, off, len, en, v, c);
    }
    std::uint32_t rd_ok(std::uint32_t off, unsigned len, std::uint64_t c) {
        const auto a = rd(off, len, c);
        CHECK_EQ(a.outcome, access_outcome::ok);
        return a.rdata;
    }
    void wr_ok(std::uint32_t off, unsigned len, std::uint32_t v, std::uint64_t c,
               std::uint8_t en = 0) {
        CHECK_EQ(wr(off, len, v, c, en).outcome, access_outcome::ok);
    }
    bool dbg_w(std::uint32_t off, std::uint32_t v, std::uint64_t c, unsigned len = 4) {
        return e.debug_write(off, len, std::uint8_t((1u << len) - 1), v, c);
    }
    debug_result dbg_r(std::uint32_t off, std::uint64_t c, unsigned len = 4) {
        return e.debug_read(off, len, std::uint8_t((1u << len) - 1), c);
    }
};

using dmem_rig = rig<data_core>;
using imem_rig = rig<instruction_core>;

} // namespace

TEST_CASE("MAP-05: the size domains, and sizes that cannot be modelled") {
    for (std::uint32_t b : {256u, 512u, 1024u}) CHECK(imem_size_allowed(b));
    for (std::uint32_t b : {0u, 128u, 384u, 2048u, 4096u}) CHECK(!imem_size_allowed(b));
    for (std::uint32_t b : {256u, 512u, 1024u, 2048u, 4096u}) CHECK(dmem_size_allowed(b));
    for (std::uint32_t b : {0u, 128u, 384u, 768u, 8192u}) CHECK(!dmem_size_allowed(b));
    bool threw = false;
    try {
        data_core bad(6);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
    data_core d(512);
    CHECK_EQ(d.words(), std::size_t{128});
}

TEST_CASE("MEM-04: every word is 0 after the reset edge; nothing is defined before it") {
    dmem_rig m(frame({{1, RUN}}), 256);
    CHECK(!m.core.ready());
    CHECK(!m.dbg_r(0, 0).transferred); // R2: before the first reset edge
    CHECK_EQ(m.rd(0, 4, 0).outcome, access_outcome::initiator_contract);
    CHECK_EQ(m.rd_ok(0, 4, 1), 0u);
    CHECK_EQ(m.rd_ok(0xFC, 4, 2), 0u);
    CHECK(m.core.ready());
    for (std::size_t i = 0; i < m.core.words(); ++i) CHECK_EQ(m.core.word(i), 0u);
}

TEST_CASE("KSB-01, MEM-03: a store takes effect at its closing edge, enabled bytes only") {
    dmem_rig m(frame({{1, RUN}}), 256);
    m.wr_ok(8, 4, 0x11223344, 1);
    CHECK_EQ(m.dbg_r(8, 1).value, 0u); // still the old value during the store's own cycle
    CHECK_EQ(m.rd_ok(8, 4, 2), 0x11223344u);
    m.wr_ok(9, 1, 0xAA, 3); // SB: lane 1
    CHECK_EQ(m.rd_ok(8, 4, 4), 0x1122AA44u);
    m.wr_ok(10, 2, 0xBEEF, 5); // SH: lanes 2 and 3
    CHECK_EQ(m.rd_ok(8, 4, 6), 0xBEEFAA44u);
    m.wr_ok(8, 4, 0xFFFFFFFF, 7, 0b0101); // ksb_be = 0101: lanes 0 and 2 only
    CHECK_EQ(m.rd_ok(8, 4, 8), 0xBEFFAAFFu);
    CHECK_EQ(m.core.word(2), 0xBEFFAAFFu);
    CHECK_EQ(m.core.word(1), 0u); // neighbours untouched
    CHECK_EQ(m.core.word(3), 0u);
    CHECK_EQ(m.e.stats().writes, 4u);
    CHECK_EQ(m.e.stats().reads, 4u);
    CHECK(m.faults.empty());
}

TEST_CASE("C1.4, KSB-02: byte and halfword reads return the addressed bytes") {
    dmem_rig m(frame({{1, RUN}}), 256);
    m.wr_ok(0x40, 4, 0x11223344, 1);
    CHECK_EQ(m.rd_ok(0x40, 1, 2), 0x44u);
    CHECK_EQ(m.rd_ok(0x41, 1, 3), 0x33u);
    CHECK_EQ(m.rd_ok(0x43, 1, 4), 0x11u);
    CHECK_EQ(m.rd_ok(0x42, 2, 5), 0x1122u);
    CHECK_EQ(m.rd_ok(0x40, 2, 6), 0x3344u);
    const auto d = m.dbg_r(0x41, 7, 1);
    CHECK(d.transferred);
    CHECK_EQ(d.value, 0x33u);
}

TEST_CASE("C1.2, C1.4: misaligned, odd-length or out-of-window accesses are initiator bugs") {
    dmem_rig m(frame({{1, RUN}}), 256);
    const std::vector<std::pair<std::uint32_t, unsigned>> bad = {
        {0x02, 4}, {0x01, 2}, {0x00, 3}, {0x100, 4}, {0x1FC, 4}};
    std::uint64_t c = 1;
    for (const auto& [off, len] : bad) {
        const auto r = m.e.access(R::op::read, off, len, 0xF >> (4 - (len > 4 ? 4 : len)), 0, c++);
        CHECK_EQ(r.outcome, access_outcome::initiator_contract);
        CHECK_EQ(std::string(r.code), std::string("malformed-access"));
    }
    // An enable outside the access (here byte 1 of a one-byte store) is an initiator bug too.
    CHECK_EQ(m.e.access(R::op::write, 0x10, 1, 0x3, 0xFFFF, c++).outcome,
             access_outcome::initiator_contract);
    CHECK_EQ(m.faults.count(), bad.size() + 1);
    CHECK_EQ(m.rd_ok(0x10, 4, c++), 0u);
    // B9: the window is DMEM_BYTES; with 512 bytes, offset 0x100 is a real word.
    dmem_rig big(frame({{1, RUN}}), 512);
    big.wr_ok(0x100, 4, 0xCAFE, 1);
    CHECK_EQ(big.rd_ok(0x100, 4, 2), 0xCAFEu);
    CHECK_EQ(big.core.word(64), 0xCAFEu);
    CHECK_EQ(big.core.word(0), 0u); // no aliasing inside the memory: the decoder strips bits
}

TEST_CASE("R8 c, MEM-04: a store in the first reset cycle is cancelled; reset zeroes memory") {
    dmem_rig m(frame({{1, RUN}, {5, RST}, {6, RUN}}), 256);
    m.wr_ok(0, 4, 0x12345678, 1);
    CHECK_EQ(m.rd_ok(0, 4, 2), 0x12345678u);
    m.wr_ok(4, 4, 0xDEADBEEF, 5); // admitted: ctrl(4) running, ctrl(5) reset (K2 b)
    CHECK_EQ(m.rd_ok(0, 4, 7), 0u);
    CHECK_EQ(m.rd_ok(4, 4, 8), 0u);
    CHECK_EQ(m.e.stats().reset_cancels, 1u);
    CHECK_EQ(m.e.stats().reset_edges, 2u);
    CHECK(m.faults.empty());
}

TEST_CASE("R6, R8 f, RST-02: boot_hold keeps memory; a store in its first cycle commits") {
    dmem_rig m(frame({{1, RUN}, {3, HOLD}, {7, RUN}}), 256);
    m.wr_ok(0x10, 4, 0xA5A5A5A5, 1);
    m.wr_ok(0x14, 4, 0x5A5A5A5A, 3); // ctrl(2) running, ctrl(3) held: K2 b', committed
    const auto refused = m.wr(0x18, 4, 1, 4); // held in both: KSB-04
    CHECK_EQ(refused.outcome, access_outcome::initiator_contract);
    CHECK_EQ(std::string(refused.code), std::string("access-during-boot-hold"));
    CHECK_EQ(m.rd_ok(0x10, 4, 8), 0xA5A5A5A5u);
    CHECK_EQ(m.rd_ok(0x14, 4, 9), 0x5A5A5A5Au);
    CHECK_EQ(m.rd_ok(0x18, 4, 10), 0u);
    CHECK_EQ(m.e.stats().reset_edges, 1u);
}

TEST_CASE("R8 g: the backdoor writes only while boot_hold is applied and reset is not") {
    // ctrl: reset 0-2, held 3-8, running 9-11, reset 12, running from 13.
    dmem_rig m(frame({{3, HOLD}, {9, RUN}, {12, RST}, {13, RUN}}), 256);
    CHECK(!m.dbg_w(0, 0x111, 0)); // before the first reset edge
    CHECK(!m.dbg_w(0, 0x222, 2)); // in reset
    CHECK(!m.dbg_w(0, 0x333, 3)); // ctrl(2) still asserts reset
    CHECK(m.dbg_w(0, 0x444, 4));  // held in ctrl(3) and ctrl(4)
    CHECK(m.dbg_w(5, 0x99, 5, 1)); // a byte, lane 1 of word 1
    CHECK_EQ(m.dbg_r(0, 6).value, 0x444u);
    CHECK_EQ(m.rd_ok(0, 4, 10), 0x444u); // survives the release (MEM-04 only clears at reset)
    CHECK_EQ(m.rd_ok(4, 4, 11), 0x9900u);
    CHECK(!m.dbg_w(0, 0x555, 11)); // after release
    CHECK_EQ(m.rd_ok(0, 4, 14), 0u); // the reset at edge 13 cleared the accepted word
    CHECK_EQ(m.faults.count(), 4u);
    CHECK_EQ(m.faults.first()->code, std::string("debug-write-outside-boot-hold"));
    CHECK_EQ(m.e.stats().writes, 0u); // debug transport changes no statistic (C1.6)
    CHECK_EQ(m.e.stats().reads, 3u);
}

TEST_CASE("R8 g: no backdoor in the first held cycle, nor where reset meets the hold") {
    dmem_rig m(frame({{1, RUN}, {5, HOLD}, {8, HOLD_RST}, {9, HOLD}}), 256);
    CHECK(!m.dbg_w(0, 1, 5)); // ctrl(4) was running: a store admitted in cycle 5 may still land
    CHECK(m.dbg_w(0, 2, 6));
    CHECK(!m.dbg_w(4, 3, 8)); // ctrl(8) asserts reset: edge 9 would erase it
    CHECK(!m.dbg_w(4, 3, 9)); // ctrl(8) asserted reset
    CHECK(m.dbg_w(4, 4, 10));
    CHECK_EQ(m.dbg_r(0, 10).value, 0u); // the reset at edge 9 cleared word 0
    CHECK_EQ(m.dbg_r(4, 10).value, 4u);
}

TEST_CASE("R8 g: no backdoor before the first reset edge, even with boot_hold applied") {
    imem_rig m(scripted_control(HOLD), 1024); // never reset: memory content is undefined
    CHECK(!m.dbg_w(0, 1, 3));
    CHECK(!m.dbg_r(0, 3).transferred);
    CHECK_EQ(m.faults.first()->code, std::string("debug-write-outside-boot-hold"));
    CHECK(!m.core.ready());
}

TEST_CASE("R8 g: a malformed backdoor write is refused") {
    dmem_rig m(frame({{1, HOLD}}), 256);
    CHECK(!m.dbg_w(0x100, 1, 3)); // outside DMEM_BYTES: never aliased onto a real word
    CHECK(!m.dbg_w(0x2, 1, 3));   // misaligned word
    CHECK_EQ(m.faults.first()->code, std::string("malformed-debug-write"));
    CHECK_EQ(m.dbg_r(0, 3).value, 0u);
}

TEST_CASE("C1.6: debug reads change nothing and count nothing") {
    dmem_rig m(frame({{1, RUN}}), 256);
    m.wr_ok(0, 4, 7, 1);
    const auto before = m.e.stats();
    CHECK_EQ(m.dbg_r(0, 2).value, 7u);
    CHECK_EQ(m.dbg_r(0x100, 2).transferred, false);
    CHECK_EQ(m.e.stats().reads, before.reads);
    CHECK_EQ(m.e.stats().writes, before.writes);
    CHECK_EQ(m.rd_ok(0, 4, 2), 7u); // and the access in cycle 2 is still the first one there
}

TEST_CASE("MEM-01: the fetch port reads pc[IMEM_AW+1:2]; higher pc bits alias") {
    imem_rig m(frame({{1, HOLD}, {4, RUN}}), 1024);
    CHECK(m.dbg_w(0x008, 0x00100093, 2));
    CHECK(m.dbg_w(0x3FC, 0x0000006F, 3));
    CHECK_EQ(m.e.port_read(0x008, 4, 0xF, 5).rdata, 0x00100093u);
    CHECK_EQ(m.e.port_read(0x408, 4, 0xF, 6).rdata, 0x00100093u);
    CHECK_EQ(m.e.port_read(0xFFFFFFFC, 4, 0xF, 7).rdata, 0x0000006Fu);
    CHECK_EQ(m.e.stats().reads, 3u);
    imem_rig small(frame({{1, HOLD}, {4, RUN}}), 256);
    CHECK(small.dbg_w(0x008, 0xABCD, 2));
    CHECK(!small.dbg_w(0x108, 0x1, 3)); // a debug write is never aliased
    CHECK(!small.dbg_w(0x00C, 0xAB, 3, 1)); // MEM-02: the boot port writes whole words only
    CHECK_EQ(small.dbg_r(0x00C, 3).value, 0u);
    CHECK_EQ(small.e.port_read(0x108, 4, 0xF, 5).rdata, 0xABCDu);
    CHECK(m.faults.empty());
}

TEST_CASE("MEM-01: a fetch is a pure read needing the frame only through c - 1") {
    scripted_control f(RST, 4); // published through cycle 4 only
    f.set_from(1, RUN);
    imem_rig m(std::move(f), 1024);
    const auto fetched = m.e.port_read(0, 4, 0xF, 5);
    CHECK_EQ(fetched.outcome, access_outcome::ok);
    CHECK_EQ(fetched.rdata, 0u);
    CHECK_EQ(m.e.applied(), 5u);
    CHECK(m.faults.empty());
    // A KSB access in cycle 5 would need ctrl(5): the port read is not one.
    CHECK_EQ(m.e.access(R::op::read, 0, 4, 0xF, 0, 5).outcome, access_outcome::model_fault);
}

TEST_CASE("MEM-01: fetch-port contract: aligned words only, and nothing before reset") {
    imem_rig m(frame({{1, RUN}}), 1024);
    const auto early = m.e.port_read(0, 4, 0xF, 0);
    CHECK_EQ(early.outcome, access_outcome::initiator_contract);
    CHECK_EQ(std::string(early.code), std::string("access-before-reset"));
    CHECK_EQ(m.e.port_read(2, 4, 0xF, 1).outcome, access_outcome::initiator_contract);
    CHECK_EQ(m.e.port_read(0, 2, 0x3, 2).outcome, access_outcome::initiator_contract);
    CHECK_EQ(m.e.access(R::op::write, 0, 4, 0xF, 1, 3).outcome,
             access_outcome::initiator_contract); // MAP-07, MEM-02: no KSB write reaches IMEM
    // The port reads one whole enabled word: the caller's enables reach the decode unchanged.
    for (const std::uint8_t en : {0x0, 0x5, 0x7, 0xE}) {
        const auto r = m.e.port_read(0, 4, en, 4);
        CHECK_EQ(r.outcome, access_outcome::initiator_contract);
        CHECK_EQ(std::string(r.code ? r.code : ""), std::string("malformed-access"));
    }
    CHECK_EQ(m.faults.count(), 8u);
    CHECK_EQ(m.e.stats().reads, 0u);
    CHECK_EQ(m.e.port_read(0, 4, 0xF, 4).outcome, access_outcome::ok);
}

TEST_CASE("MEM-04, R6: IMEM is zeroed by reset, kept by boot_hold") {
    imem_rig m(frame({{1, HOLD}, {4, RUN}, {6, HOLD}, {8, RUN}, {10, RST}, {11, RUN}}), 512);
    CHECK(m.dbg_w(0x10, 0x13, 2));
    CHECK_EQ(m.e.port_read(0x10, 4, 0xF, 9).rdata, 0x13u);  // through a second hold
    CHECK_EQ(m.e.port_read(0x10, 4, 0xF, 12).rdata, 0u);    // reset at edge 11
}

TEST_CASE("Closed form: idle edges change nothing (advance_idle equals n steps)") {
    dmem_rig a(frame({{1, RUN}}), 256), b(frame({{1, RUN}}), 256);
    a.wr_ok(0, 4, 0x77, 1);
    b.wr_ok(0, 4, 0x77, 1);
    a.e.advance_to(100000); // one closed-form jump
    for (std::uint64_t k = 2; k <= 100; ++k) b.e.advance_to(k); // edge by edge
    CHECK_EQ(a.core.word(0), 0x77u);
    CHECK_EQ(b.core.word(0), 0x77u);
    CHECK_EQ(a.e.next_deadline().has_value(), false);
}

int main() { return kalam::test::run_all(); }
