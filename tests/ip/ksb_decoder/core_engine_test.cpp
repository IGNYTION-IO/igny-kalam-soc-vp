// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : core_engine_test.cpp
// Created     : 2026-11-26
// Description : KSB address decoder core with the shared edge engine.
// =============================================================================
// KSB address decoder: MAP-01 selection and the unmapped answer through the shared edge engine,
// without SystemC. Expected values are typed by hand from Spec v1.2.1 (section 3, MAP-01, MAP-02,
// MAP-05, MAP-07, KSB-04, KSB-05) and Kalam IP contract 3 (C1.2, C1.5', C1.6, K2).
//
// Timeline used throughout: ctrl(0) asserts reset, so edge 1 is the reset edge.
#include "../common/check.hpp"

#include <kalam/ip/engine.hpp>
#include <kalam/ip/ksb_decoder/decoder_core.hpp>

#include <stdexcept>
#include <string>
#include <vector>

using namespace kalam::ip;
using namespace kalam::ip::ksb_decoder;
namespace R = kalam::regs;

namespace {

constexpr ctrl_state RUN{true, false, false};
constexpr ctrl_state RST{false, false, false};
constexpr ctrl_state HOLD{true, true, false};
constexpr std::uint64_t P = 10;

// The default Kalam v1.2.1 instances: GPIO, counters, SPIM, SPIS, I2CM, I2CS, SIMCTL (section 3).
const std::vector<unsigned> DEFAULT_SLOTS{0, 1, 2, 3, 4, 5, 15};

struct observer final : engine_observer {
    std::vector<std::string> infos, errors;
    void deliver(const output_record&) override { errors.emplace_back("record"); }
    void diagnostic(severity s, const char* code, const std::string&) override {
        (s == severity::info ? infos : errors).emplace_back(code);
    }
};

scripted_control frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST);
    for (const auto& [c, s] : changes) f.set_from(c, s);
    return f;
}

struct rig {
    scripted_control frame;
    sticky_fault_sink faults;
    observer obs;
    unmapped_core core;
    engine e;
    explicit rig(scripted_control f)
        : frame(std::move(f)), e("soc.decoder", core, frame, faults, obs, P) {
        e.power_on();
    }
    access_result rd(std::uint32_t a, unsigned len, std::uint64_t c, std::uint8_t en = 0) {
        if (!en) en = std::uint8_t((1u << len) - 1);
        return e.access(R::op::read, a, len, en, 0, c);
    }
    access_result wr(std::uint32_t a, unsigned len, std::uint32_t v, std::uint64_t c,
                     std::uint8_t en = 0) {
        if (!en) en = std::uint8_t((1u << len) - 1);
        return e.access(R::op::write, a, len, en, v, c);
    }
};

std::string code(const access_result& r) { return r.code ? r.code : ""; }

} // namespace

TEST_CASE("MAP-01, KSB-05: region addr[31:28], slot addr[11:8], one target per address") {
    const address_map m(256, DEFAULT_SLOTS);
    struct row { std::uint32_t a; target to; unsigned slot; std::uint32_t off; const char* rule; };
    const std::vector<row> rows{
        {0x10000000, target::dmem, 0, 0x00, "MAP-01"},
        {0x100000FC, target::dmem, 0, 0xFC, "MAP-01"},
        {0x20000000, target::peripheral, 0, 0x00, "MAP-01"},  // GPIO
        {0x20000014, target::peripheral, 0, 0x14, "MAP-01"},
        {0x20000104, target::peripheral, 1, 0x04, "MAP-01"},  // counters
        {0x20000200, target::peripheral, 2, 0x00, "MAP-01"},  // SPI master
        {0x20000308, target::peripheral, 3, 0x08, "MAP-01"},  // SPI slave mailbox
        {0x20000400, target::peripheral, 4, 0x00, "MAP-01"},  // I2C master
        {0x2000050C, target::peripheral, 5, 0x0C, "MAP-01"},  // I2C slave
        {0x20000F00, target::peripheral, 15, 0x00, "MAP-01"}, // simulation control
        {0x20000FFC, target::peripheral, 15, 0xFC, "MAP-01"},
    };
    for (const auto& r : rows) {
        const auto got = m.select(r.a);
        CHECK_EQ(got.to, r.to);
        CHECK_EQ(got.slot, r.slot);
        CHECK_EQ(got.offset, r.off);
        CHECK_EQ(std::string(got.rule), std::string(r.rule));
    }
}

TEST_CASE("MAP-01, MAP-05: each region aliases within its own window, whatever DMEM_BYTES") {
    const address_map small(256, DEFAULT_SLOTS), big(4096, DEFAULT_SLOTS);
    CHECK_EQ(small.select(0x10000144).offset, 0x44u);
    CHECK_EQ(small.select(0x1FFFFFFC).offset, 0xFCu);
    CHECK_EQ(big.select(0x10000144).offset, 0x144u);
    CHECK_EQ(big.select(0x1ABCDE44).offset, 0xE44u);
    CHECK_EQ(big.select(0x1FFFFFFC).offset, 0xFFCu);
    CHECK_EQ(big.select(0x1FFFFFFC).to, target::dmem); // the map does not change with the size
    // Region 0x2: addr[27:12] are ignored, the offset is addr[7:0].
    for (const std::uint32_t a : {0x20000104u, 0x2FFFF104u, 0x2ABCD104u, 0x20001104u}) {
        const auto r = small.select(a);
        CHECK_EQ(r.to, target::peripheral);
        CHECK_EQ(r.slot, 1u);
        CHECK_EQ(r.offset, 0x04u);
    }
}

TEST_CASE("MAP-02, MAP-07: free slots, other regions and the IMEM region select nothing") {
    const address_map m(256, DEFAULT_SLOTS);
    for (unsigned slot = 6; slot <= 14; ++slot) { // the free instance slots
        const auto r = m.select(0x20000000u | (slot << 8) | 0x10u);
        CHECK_EQ(r.to, target::unmapped);
        CHECK_EQ(r.offset, 0x20000000u | (slot << 8) | 0x10u); // the full address, unchanged
        CHECK_EQ(std::string(r.rule), std::string("MAP-02"));
    }
    for (std::uint32_t region = 3; region <= 15; ++region) {
        const auto r = m.select((region << 28) | 0x104u);
        CHECK_EQ(r.to, target::unmapped);
        CHECK_EQ(std::string(r.rule), std::string("MAP-02"));
    }
    for (const std::uint32_t a : {0x00000000u, 0x000003FCu, 0x00000400u, 0x0FFFFFFCu}) {
        const auto r = m.select(a);
        CHECK_EQ(r.to, target::unmapped);
        CHECK_EQ(r.offset, a);
        CHECK_EQ(std::string(r.rule), std::string("MAP-07"));
    }
    // A slot holds an instance only if the configuration says so: an added instance at slot 6.
    const address_map added(256, {0, 6});
    CHECK_EQ(added.select(0x20000604).to, target::peripheral);
    CHECK_EQ(added.select(0x20000604).slot, 6u);
    CHECK_EQ(added.select(0x20000104).to, target::unmapped);
    CHECK(added.occupied(6));
    CHECK(!added.occupied(1));
    CHECK(!added.occupied(16));
}

TEST_CASE("Construction refuses a DMEM size it cannot alias and an invalid slot table") {
    for (const std::uint32_t bytes : {0u, 2u, 384u, 1000u}) {
        bool threw = false;
        try {
            address_map m(bytes, DEFAULT_SLOTS);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
    for (const auto& slots : {std::vector<unsigned>{16}, std::vector<unsigned>{0, 1, 0}}) {
        bool threw = false;
        try {
            address_map m(256, slots);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
    const address_map m(4, {15, 0, 1});
    CHECK(m.slots() == std::vector<unsigned>({0, 1, 15}));
    CHECK_EQ(m.dmem_bytes(), 4u);
}

TEST_CASE("MAP-02: an unmapped load returns 0 at any width, a store has no effect; both counted") {
    rig r(frame({{1, RUN}}));
    CHECK_EQ(r.wr(0x30000000, 4, 0xDEADBEEF, 2).outcome, access_outcome::ok);
    const auto w = r.rd(0x30000000, 4, 3);
    CHECK_EQ(w.outcome, access_outcome::ok);
    CHECK_EQ(w.rdata, 0u);
    CHECK_EQ(r.rd(0x30000001, 1, 4).rdata, 0u);
    CHECK_EQ(r.rd(0x00000002, 2, 5).rdata, 0u);
    CHECK_EQ(r.wr(0x00000003, 1, 0xFF, 6).outcome, access_outcome::ok);   // MAP-07: SB to IMEM
    CHECK_EQ(r.rd(0x00000000, 4, 7, 0x5).outcome, access_outcome::ok); // enables inside the access
    CHECK_EQ(r.e.stats().reads, 4u);
    CHECK_EQ(r.e.stats().writes, 2u);
    CHECK_EQ(r.e.stats().holes, 0u);
    CHECK_EQ(r.e.stats().contract_errors, 0u);
    CHECK(r.obs.infos.empty());
    CHECK(r.obs.errors.empty());
    CHECK(r.faults.empty());
    r.e.advance_to(20); // the staged stores reach their edges and change nothing
    CHECK_EQ(r.e.stats().model_faults, 0u);
}

TEST_CASE("C1.5': a misaligned, odd-length or out-of-access-enable unmapped access is refused") {
    rig r(frame({{1, RUN}}));
    const std::vector<access_result> bad{
        r.rd(0x30000002, 4, 2), r.wr(0x30000001, 2, 0, 3), r.rd(0x30000000, 3, 4),
        r.rd(0x30000000, 1, 5, 0x3), r.wr(0x30000000, 2, 0, 6, 0x4)};
    for (const auto& b : bad) {
        CHECK_EQ(b.outcome, access_outcome::initiator_contract);
        CHECK_EQ(code(b), std::string("malformed-access"));
    }
    CHECK_EQ(r.e.stats().contract_errors, 5u);
    CHECK_EQ(r.e.stats().reads + r.e.stats().writes, 0u);
}

TEST_CASE("KSB-04, K2: unmapped accesses obey admission like any IP's") {
    // Reset at edge 1, run, boot_hold from cycle 4, reset again from cycle 7, run from 10.
    rig r(frame({{1, RUN}, {4, HOLD}, {7, RST}, {10, RUN}}));
    const auto before = r.rd(0x30000000, 4, 0);
    CHECK_EQ(code(before), std::string("access-before-reset"));
    CHECK_EQ(r.rd(0x30000000, 4, 2).outcome, access_outcome::ok);
    const auto second = r.rd(0x30000004, 4, 2);
    CHECK_EQ(code(second), std::string("second-access-in-cycle"));
    CHECK_EQ(code(r.rd(0x30000000, 4, 5)), std::string("access-during-boot-hold"));
    CHECK_EQ(code(r.wr(0x00000000, 4, 1, 8)), std::string("access-during-reset"));
    CHECK_EQ(r.rd(0x30000000, 4, 11).outcome, access_outcome::ok);
    CHECK_EQ(r.e.stats().reads, 2u);
    CHECK_EQ(r.e.stats().contract_errors, 4u);
    CHECK_EQ(r.faults.count(), 4u);
}

TEST_CASE("C1.6: an unmapped debug read transfers nothing and a debug write is refused") {
    rig r(frame({{1, HOLD}}));
    CHECK(!r.e.debug_read(0x30000000, 4, 0xF, 3).transferred);
    CHECK(!r.e.debug_read(0x00000000, 4, 0xF, 3).transferred);
    CHECK(r.faults.empty());
    CHECK(!r.e.debug_write(0x00000000, 4, 0xF, 0x13, 3)); // no backdoor into IMEM here
    CHECK(r.faults.first() && r.faults.first()->code == "peripheral-debug-write");
    CHECK_EQ(r.e.stats().reads + r.e.stats().writes, 0u);
}

TEST_CASE("A reset edge leaves the unmapped answer unchanged") {
    rig r(frame({{1, RUN}, {3, RST}, {4, RUN}}));
    CHECK_EQ(r.wr(0x30000000, 4, 7, 2).outcome, access_outcome::ok);
    CHECK_EQ(r.rd(0x30000000, 4, 5).rdata, 0u);
    CHECK_EQ(r.e.stats().reset_edges, 2u);
    CHECK_EQ(r.e.stats().model_faults, 0u);
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
