// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views_test.cpp
// Created     : 2026-11-26
// Description : Memory untimed and loosely timed views.
// =============================================================================
// Memory UT and LT views over TLM: DMEM byte lanes and the closing-edge store with and without
// temporal decoupling, the boot backdoor through debug transport, the IMEM fetch port (aliasing,
// read-only, needing the frame only through c - 1), size refusals and statistics.
// Expected values are typed by hand from Spec v1.2.1 (MAP-05, MEM-01..MEM-04, KSB-01, KSB-02) and
// Kalam IP contract 3 (C1.4, C1.6, R6, R8 g).
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/memory/memory_views.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <sstream>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace M = kalam::ip::memory;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false}, HOLD{true, true, false};
using cat = kalam::access_status::category;
constexpr unsigned char ON = TLM_BYTE_ENABLED, OFF = TLM_BYTE_DISABLED;

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }

scripted_control make_frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes,
                            std::uint64_t horizon = no_cycle - 1) {
    scripted_control f(RST, horizon);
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

// Debug transport: the bytes transferred, as a loader or debugger sees them.
unsigned dbg(initiator& i, tlm::tlm_command cmd, std::uint32_t off, std::uint32_t& v,
             unsigned len = 4) {
    tlm::tlm_generic_payload gp;
    unsigned char data[4];
    for (unsigned k = 0; k < 4; ++k) data[k] = (v >> (8 * k)) & 0xff;
    gp.set_command(cmd);
    gp.set_address(off);
    gp.set_data_ptr(data);
    gp.set_data_length(len);
    gp.set_streaming_width(len);
    const unsigned n = i.socket->transport_dbg(gp);
    if (cmd == tlm::TLM_READ_COMMAND) {
        v = 0;
        for (unsigned k = 0; k < len; ++k) v |= std::uint32_t(data[k]) << (8 * k);
    }
    return n;
}
unsigned dbg_write(initiator& i, std::uint32_t off, std::uint32_t v, unsigned len = 4) {
    return dbg(i, tlm::TLM_WRITE_COMMAND, off, v, len);
}
std::uint32_t dbg_read(initiator& i, std::uint32_t off, unsigned len = 4) {
    std::uint32_t v = 0;
    CHECK_EQ(dbg(i, tlm::TLM_READ_COMMAND, off, v, len), len);
    return v;
}

// ---- DMEM -----------------------------------------------------------------------------------

struct dmem_lt_bench : sc_module {
    scripted_control frame;
    sticky_fault_sink faults;
    std::unique_ptr<M::dmem::lt> dmem;
    initiator cpu{"cpu"};
    dmem_lt_bench(sc_module_name n, scripted_control f, std::uint32_t bytes = 256)
        : sc_module(n), frame(std::move(f)) {
        dmem = std::make_unique<M::dmem::lt>("dmem", manifest_identity(), frame, faults, T, bytes);
        cpu.socket.bind(dmem->socket);
    }
};

// SW, SB, SH and a masked SW, then the reads, each at the time of its own cycle (KSB-01).
struct dmem_lanes : dmem_lt_bench {
    bool synced;
    std::vector<std::uint32_t> v;
    std::uint32_t dbg_in_store_cycle = 1;
    initiator::result misaligned{}, outside{};
    dmem_lanes(sc_module_name n, bool sync) : dmem_lt_bench(n, make_frame({{1, RUN}})), synced(sync) {
        SC_THREAD(script);
    }
    sc_time at(std::uint64_t k) {
        if (!synced) return at_edge(k);
        wait_until(at_edge(k));
        return SC_ZERO_TIME;
    }
    void script() {
        cpu.write(0x20, 0x11223344, at(5));
        if (synced) dbg_in_store_cycle = dbg_read(cpu, 0x20); // cycle 5: not yet stored
        const auto sb = cpu.access(tlm::TLM_WRITE_COMMAND, 0x21, 0xAA, at(6), 1);
        CHECK(sb.response == tlm::TLM_OK_RESPONSE);
        const auto sh = cpu.access(tlm::TLM_WRITE_COMMAND, 0x22, 0xBEEF, at(7), 2);
        CHECK(sh.response == tlm::TLM_OK_RESPONSE);
        const unsigned char be[4] = {ON, OFF, ON, OFF};
        const auto masked = cpu.access(tlm::TLM_WRITE_COMMAND, 0x20, 0xFFFFFFFF, at(8), 4, be, 4);
        CHECK(masked.response == tlm::TLM_OK_RESPONSE);
        v.push_back(cpu.read(0x20, at(9)));
        v.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x21, 0, at(10), 1).data);
        v.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x22, 0, at(11), 2).data);
        misaligned = cpu.access(tlm::TLM_READ_COMMAND, 0x22, 0, at(12), 4);
        outside = cpu.access(tlm::TLM_WRITE_COMMAND, 0x100, 1, at(13), 4);
    }
};

// R8 g over debug transport: refused before reset and in the first held cycle, accepted while
// held, refused after release; the word survives the release.
struct dmem_backdoor : dmem_lt_bench {
    unsigned before_reset = 9, first_hold = 9, held = 0, held_byte = 0, released = 9;
    std::uint32_t word = 0, byte_word = 0, dbg_value = 0;
    explicit dmem_backdoor(sc_module_name n)
        : dmem_lt_bench(n, make_frame({{1, RUN}, {3, HOLD}, {8, RUN}})) {
        SC_THREAD(script);
    }
    void script() {
        before_reset = dbg_write(cpu, 0, 0x1);
        wait_until(at_edge(3));
        first_hold = dbg_write(cpu, 0, 0x2);
        wait_until(at_edge(4));
        held = dbg_write(cpu, 0, 0xCAFEF00D);
        held_byte = dbg_write(cpu, 6, 0x5A, 1);
        dbg_value = dbg_read(cpu, 0);
        wait_until(at_edge(9));
        released = dbg_write(cpu, 0, 0x3);
        word = cpu.read(0, at_edge(1));
        byte_word = cpu.read(4, at_edge(2));
    }
};

struct dmem_ut_bench : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<M::dmem::ut> dmem;
    initiator cpu{"cpu"};
    explicit dmem_ut_bench(sc_module_name n, std::uint32_t bytes = 256) : sc_module(n) {
        dmem = std::make_unique<M::dmem::ut>("dmem", manifest_identity(), faults, bytes);
        cpu.socket.bind(dmem->socket);
    }
};

struct dmem_ut_flow final : dmem_ut_bench {
    unsigned loaded = 0, after_release = 9, hold_before_reset = 9;
    std::vector<std::uint32_t> v;
    explicit dmem_ut_flow(sc_module_name n) : dmem_ut_bench(n, 1024) { SC_THREAD(script); }
    void script() {
        dmem->reset();
        dmem->set_boot_hold(true);
        loaded = dbg_write(cpu, 0x3FC, 0x12345678);
        dmem->set_boot_hold(false);
        v.push_back(cpu.read(0x3FC));
        cpu.write(0x200, 0xA5A5A5A5);
        v.push_back(cpu.read(0x200)); // each UT access is consumed at its edge
        v.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x3FF, 0, SC_ZERO_TIME, 1).data);
        after_release = dbg_write(cpu, 0, 1);
        // Reset while held: the cycle after the reset edge is not yet a backdoor cycle (R8 g).
        dmem->set_boot_hold(true);
        dmem->reset();
        hold_before_reset = dbg_write(cpu, 0, 2);
        v.push_back(dbg_read(cpu, 0x3FC)); // MEM-04: cleared by the reset
    }
};

// ---- IMEM -----------------------------------------------------------------------------------

struct imem_lt_bench : sc_module {
    scripted_control frame;
    sticky_fault_sink faults;
    std::unique_ptr<M::imem::lt> imem;
    initiator cpu{"cpu"};
    imem_lt_bench(sc_module_name n, scripted_control f, std::uint32_t bytes = 1024)
        : sc_module(n), frame(std::move(f)) {
        imem = std::make_unique<M::imem::lt>("imem", manifest_identity(), frame, faults, T, bytes);
        cpu.socket.bind(imem->socket);
    }
};

// Boot load under hold, then fetches. The frame is published only through cycle 9 and the last
// fetch is in cycle 10: a fetch needs ctrl only through c - 1 (MEM-01).
struct imem_fetch final : imem_lt_bench {
    unsigned loaded = 0, loaded_outside = 9;
    std::uint32_t dbg_value = 0;
    std::vector<std::uint32_t> v;
    initiator::result store{}, misaligned{}, half{}, last{};
    explicit imem_fetch(sc_module_name n)
        : imem_lt_bench(n, make_frame({{1, HOLD}, {4, RUN}}, 9)) {
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(2));
        loaded = dbg_write(cpu, 0x008, 0x00100093) + dbg_write(cpu, 0x3FC, 0x0000006F);
        loaded_outside = dbg_write(cpu, 0x408, 0xDEAD); // never aliased
        dbg_value = dbg_read(cpu, 0x008);
        // Decoupled from cycle 2: the delay to edge k is at_edge(k - 2).
        v.push_back(cpu.read(0x008, at_edge(1))); // cycle 3: hold still applied, as MEM-01 allows
        v.push_back(cpu.read(0x408, at_edge(2)));
        v.push_back(cpu.read(0x7FC, at_edge(3)));
        store = cpu.access(tlm::TLM_WRITE_COMMAND, 0x008, 0, at_edge(4));
        misaligned = cpu.access(tlm::TLM_READ_COMMAND, 0x00A, 0, at_edge(5));
        half = cpu.access(tlm::TLM_READ_COMMAND, 0x008, 0, at_edge(6), 2);
        last = cpu.access(tlm::TLM_READ_COMMAND, 0x3FC, 0, at_edge(8)); // cycle 10
    }
};

struct imem_ut_flow final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<M::imem::ut> imem;
    initiator cpu{"cpu"};
    initiator::result early{};
    unsigned loaded = 0;
    std::vector<std::uint32_t> v;
    explicit imem_ut_flow(sc_module_name n) : sc_module(n) {
        imem = std::make_unique<M::imem::ut>("imem", manifest_identity(), faults, 256);
        cpu.socket.bind(imem->socket);
        SC_THREAD(script);
    }
    void script() {
        early = cpu.access(tlm::TLM_READ_COMMAND, 0, 0, SC_ZERO_TIME);
        imem->reset();
        imem->set_boot_hold(true);
        loaded = dbg_write(cpu, 0x0FC, 0x00000013);
        v.push_back(cpu.read(0x0FC)); // a fetch has no admission: it reads while held (MEM-01)
        imem->set_boot_hold(false);
        v.push_back(cpu.read(0x0FC));
        v.push_back(cpu.read(0x1FC)); // 256-byte IMEM: pc[7:2]
    }
};

// ---- Byte enables on reads (TLM-2.0 generic payload) ----------------------------------------

// The caller's buffer before each read: a byte the target must not touch keeps its value.
constexpr std::uint32_t CALLER = 0xA3A2A1A0;
const unsigned char FULL[4] = {ON, ON, ON, ON}, PART[4] = {ON, OFF, ON, OFF},
                    NONE[4] = {OFF, OFF, OFF, OFF}, REP[2] = {ON, OFF}, UPPER[2] = {OFF, ON};

struct masked_reads {
    std::vector<initiator::result> r;
    unsigned dbg_bytes = 0;
    std::uint32_t dbg_value = 0;
};

// A masked debug read of 0x40 into a CALLER-filled buffer.
void masked_debug(initiator& cpu, masked_reads& out) {
    tlm::tlm_generic_payload gp;
    unsigned char data[4], be[4] = {ON, OFF, ON, OFF};
    for (unsigned k = 0; k < 4; ++k) data[k] = (CALLER >> (8 * k)) & 0xff;
    gp.set_command(tlm::TLM_READ_COMMAND);
    gp.set_address(0x40);
    gp.set_data_ptr(data);
    gp.set_data_length(4);
    gp.set_streaming_width(4);
    gp.set_byte_enable_ptr(be);
    gp.set_byte_enable_length(4);
    out.dbg_bytes = cpu.socket->transport_dbg(gp);
    for (unsigned k = 0; k < 4; ++k) out.dbg_value |= std::uint32_t(data[k]) << (8 * k);
}

// Six normal reads of the word 0x11223344 at 0x40, each in its own cycle: no enable array, all
// enabled, partial, a repeated two-byte pattern, all disabled, and the upper byte of a halfword.
template <typename At>
void masked_normal(initiator& cpu, masked_reads& out, At at) {
    out.r.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x40, CALLER, at(0)));
    out.r.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x40, CALLER, at(1), 4, FULL, 4));
    out.r.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x40, CALLER, at(2), 4, PART, 4));
    out.r.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x40, CALLER, at(3), 4, REP, 2));
    out.r.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x40, CALLER, at(4), 4, NONE, 4));
    out.r.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x42, CALLER, at(5), 2, UPPER, 2));
}

struct masked_lt final : sc_module {
    scripted_control frame{make_frame({{1, HOLD}, {4, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::dmem::lt> dmem;
    std::unique_ptr<M::imem::lt> imem;
    initiator dcpu{"dcpu"}, icpu{"icpu"};
    masked_reads d, i;
    explicit masked_lt(sc_module_name n) : sc_module(n) {
        dmem = std::make_unique<M::dmem::lt>("dmem", manifest_identity(), frame, faults, T, 256);
        imem = std::make_unique<M::imem::lt>("imem", manifest_identity(), frame, faults, T, 1024);
        dcpu.socket.bind(dmem->socket);
        icpu.socket.bind(imem->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(2));
        CHECK_EQ(dbg_write(dcpu, 0x40, 0x11223344) + dbg_write(icpu, 0x40, 0x11223344), 8u);
        masked_debug(dcpu, d);
        masked_debug(icpu, i);
        const auto at = [](unsigned k) { return at_edge(3 + k); }; // cycles 5 to 10, decoupled
        masked_normal(dcpu, d, at);
        masked_normal(icpu, i, at);
    }
};

struct masked_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<M::dmem::ut> dmem;
    std::unique_ptr<M::imem::ut> imem;
    initiator dcpu{"dcpu"}, icpu{"icpu"};
    masked_reads d, i;
    explicit masked_ut(sc_module_name n) : sc_module(n) {
        dmem = std::make_unique<M::dmem::ut>("dmem", manifest_identity(), faults, 256);
        imem = std::make_unique<M::imem::ut>("imem", manifest_identity(), faults, 1024);
        dcpu.socket.bind(dmem->socket);
        icpu.socket.bind(imem->socket);
        SC_THREAD(script);
    }
    void script() {
        dmem->reset();
        imem->reset();
        dmem->set_boot_hold(true);
        imem->set_boot_hold(true);
        CHECK_EQ(dbg_write(dcpu, 0x40, 0x11223344) + dbg_write(icpu, 0x40, 0x11223344), 8u);
        dmem->set_boot_hold(false);
        imem->set_boot_hold(false);
        masked_debug(dcpu, d);
        masked_debug(icpu, i);
        const auto at = [](unsigned) { return SC_ZERO_TIME; };
        masked_normal(dcpu, d, at);
        masked_normal(icpu, i, at);
    }
};

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));

    dmem_lanes dec("dec", false);
    dmem_lanes syn("syn", true);
    dmem_backdoor bd("bd");
    dmem_ut_flow dut("dut");
    imem_fetch ifl("ifl");
    imem_ut_flow iut("iut");
    dmem_lt_bench dmem_384("dmem_384", make_frame({{1, RUN}}), 384);
    dmem_lt_bench dmem_4096("dmem_4096", make_frame({{1, RUN}}), 4096);
    imem_lt_bench imem_2048("imem_2048", make_frame({{1, RUN}}), 2048);
    imem_lt_bench imem_512("imem_512", make_frame({{1, RUN}}), 512);
    masked_lt mlt("mlt");
    masked_ut mut("mut");
    sc_start(at_edge(50));

    // DMEM: every shape is accepted; only enabled bytes are written into the caller's buffer.
    const auto dmem_case = [](const masked_reads& m) {
        const std::vector<std::uint32_t> want{0x11223344, 0x11223344, 0xA322A144,
                                              0xA322A144, 0xA3A2A1A0, 0x11A0};
        CHECK_EQ(m.r.size(), want.size());
        for (std::size_t k = 0; k < m.r.size() && k < want.size(); ++k) {
            CHECK(m.r[k].response == tlm::TLM_OK_RESPONSE);
            CHECK(m.r[k].status.result == cat::ok);
            CHECK_EQ(m.r[k].data, want[k]);
        }
        CHECK_EQ(m.dbg_bytes, 4u);
        CHECK_EQ(m.dbg_value, 0xA322A144u);
    };
    // IMEM: the fetch port takes one whole enabled word; any other shape is refused, untouched.
    const auto imem_case = [](const masked_reads& m) {
        CHECK_EQ(m.r.size(), 6u);
        if (m.r.size() != 6) return;
        for (std::size_t k : {0u, 1u}) {
            CHECK(m.r[k].response == tlm::TLM_OK_RESPONSE);
            CHECK_EQ(m.r[k].data, 0x11223344u);
        }
        for (std::size_t k : {2u, 3u, 4u, 5u}) {
            CHECK(m.r[k].response == tlm::TLM_ADDRESS_ERROR_RESPONSE);
            CHECK(m.r[k].status.result == cat::initiator_contract);
            CHECK_EQ(m.r[k].status.code, std::string("malformed-access"));
            CHECK_EQ(m.r[k].data, k == 5 ? 0xA1A0u : CALLER);
        }
        CHECK_EQ(m.dbg_bytes, 4u);
        CHECK_EQ(m.dbg_value, 0xA322A144u);
    };

    add_case("LT KSB-01, MEM-03: byte lanes, decoupled and synchronised alike", [&] {
        const std::vector<std::uint32_t> want{0xBEFFAAFF, 0xAA, 0xBEFF}; // the masked SW rewrote lane 2
        CHECK(dec.v == want);
        CHECK(syn.v == want);
        CHECK_EQ(syn.dbg_in_store_cycle, 0u);
        CHECK_EQ(dec.dmem->functional_core().word(8), 0xBEFFAAFFu);
    });
    add_case("C1.4: a misaligned or out-of-window access is an initiator-contract error", [&] {
        for (const auto* b : {&dec, &syn}) {
            CHECK(b->misaligned.response == tlm::TLM_ADDRESS_ERROR_RESPONSE);
            CHECK(b->misaligned.status.result == cat::initiator_contract);
            CHECK(b->outside.response == tlm::TLM_ADDRESS_ERROR_RESPONSE);
            CHECK_EQ(b->dmem->eng().stats().contract_errors, 2u);
        }
        CHECK(has(stats_of(*dec.dmem), "\"stats\":{\"reads\":3,\"writes\":4,"));
    });
    add_case("R6, R8 g: the boot backdoor through debug transport", [&] {
        CHECK_EQ(bd.before_reset, 0u);
        CHECK_EQ(bd.first_hold, 0u);
        CHECK_EQ(bd.held, 4u);
        CHECK_EQ(bd.held_byte, 1u);
        CHECK_EQ(bd.dbg_value, 0xCAFEF00Du);
        CHECK_EQ(bd.released, 0u);
        CHECK_EQ(bd.word, 0xCAFEF00Du);
        CHECK_EQ(bd.byte_word, 0x005A0000u);
        CHECK(bd.faults.first() && bd.faults.first()->code == "debug-write-outside-boot-hold");
        CHECK(has(stats_of(*bd.dmem), "\"stats\":{\"reads\":2,\"writes\":0,"));
    });
    add_case("UT: load under hold, run, and reset while held", [&] {
        const std::vector<std::uint32_t> want{0x12345678, 0xA5A5A5A5, 0x12, 0};
        CHECK(dut.v == want);
        CHECK_EQ(dut.loaded, 4u);
        CHECK_EQ(dut.after_release, 0u);
        CHECK_EQ(dut.hold_before_reset, 0u);
        CHECK(has(stats_of(*dut.dmem), "\"rung\":\"ut\""));
    });
    add_case("LT MEM-01: fetches alias, are read-only, and need ctrl only through c - 1", [&] {
        const std::vector<std::uint32_t> want{0x00100093, 0x00100093, 0x0000006F};
        CHECK(ifl.v == want);
        CHECK_EQ(ifl.dbg_value, 0x00100093u);
        CHECK_EQ(ifl.loaded, 8u);
        CHECK_EQ(ifl.loaded_outside, 0u);
        CHECK(ifl.store.response == tlm::TLM_GENERIC_ERROR_RESPONSE);
        CHECK(ifl.store.status.result == cat::initiator_contract);
        CHECK_EQ(ifl.store.status.code, std::string("fetch-port-write"));
        CHECK(ifl.misaligned.response == tlm::TLM_ADDRESS_ERROR_RESPONSE);
        CHECK(ifl.half.response == tlm::TLM_ADDRESS_ERROR_RESPONSE);
        CHECK(ifl.last.response == tlm::TLM_OK_RESPONSE);
        CHECK_EQ(ifl.last.data, 0x0000006Fu);
        CHECK_EQ(ifl.imem->functional_core().word(255), 0x0000006Fu);
        CHECK_EQ(ifl.imem->eng().stats().model_faults, 0u);
        CHECK(has(stats_of(*ifl.imem), "\"ip\":\"imem\""));
        CHECK(has(stats_of(*ifl.imem), "\"stats\":{\"reads\":4,\"writes\":0,"));
    });
    add_case("UT MEM-01: a fetch before reset is refused; 256-byte IMEM aliases pc[7:2]", [&] {
        CHECK(iut.early.status.result == cat::initiator_contract);
        CHECK_EQ(iut.early.status.code, std::string("access-before-reset"));
        CHECK_EQ(iut.loaded, 4u);
        const std::vector<std::uint32_t> want{0x13, 0x13, 0x13};
        CHECK(iut.v == want);
    });
    add_case("MAP-05: sizes outside the domain are refused at end of elaboration", [&] {
        CHECK_EQ(dmem_384.dmem->refusals().size(), 1u);
        if (!dmem_384.dmem->refusals().empty())
            CHECK(dmem_384.dmem->refusals()[0].find("soc.dmem_bytes = 384") != std::string::npos);
        CHECK_EQ(imem_2048.imem->refusals().size(), 1u);
        if (!imem_2048.imem->refusals().empty())
            CHECK(imem_2048.imem->refusals()[0].find("soc.imem_bytes = 2048") !=
                  std::string::npos);
        CHECK(dmem_4096.dmem->refusals().empty());
        CHECK(imem_512.imem->refusals().empty());
        CHECK(dec.dmem->refusals().empty());
        CHECK(iut.imem->refusals().empty());
        CHECK(dut.dmem->refusals().empty());
    });
    add_case("C9: statistics carry the identity and no per-register map", [&] {
        const auto s = stats_of(*syn.dmem);
        CHECK(has(s, "\"ip\":\"dmem\""));
        CHECK(has(s, "\"rung\":\"lt\""));
        CHECK(has(s, "\"config\":\"spec-default\""));
        CHECK(has(s, "\"register_reads\":{},\"register_writes\":{}"));
    });
    add_case("TLM byte enables: a DMEM read leaves disabled caller bytes untouched (LT, UT)", [&] {
        dmem_case(mlt.d);
        dmem_case(mut.d);
        CHECK_EQ(mlt.dmem->eng().stats().reads, 6u);
        CHECK_EQ(mut.dmem->eng().stats().reads, 6u);
    });
    add_case("MEM-01: the fetch port refuses any read but a whole enabled word (LT, UT)", [&] {
        imem_case(mlt.i);
        imem_case(mut.i);
        CHECK_EQ(mlt.imem->eng().stats().reads, 2u);
        CHECK_EQ(mut.imem->eng().stats().reads, 2u);
        CHECK_EQ(mlt.imem->eng().stats().contract_errors, 4u);
        CHECK_EQ(mut.imem->eng().stats().contract_errors, 4u);
    });
    add_case("CCI presets were all consumed", [&] {
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
