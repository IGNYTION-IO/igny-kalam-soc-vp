// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views_test.cpp
// Created     : 2026-11-26
// Description : KSB address decoder untimed and loosely timed views.
// =============================================================================
// KSB address decoder UT and LT views over TLM. Recording stub slaves stand in for DMEM and the
// peripherals, so each test sees exactly what the decoder forwards: the window offset (C1.2), one
// slave per access (KSB-05), the slave's response, data, delay and typed status back unchanged
// (C1.8), and the decoder's own MAP-02 and MAP-07 answers under K2 admission (C1.5').
// Expected values are typed by hand from Spec v1.2.1 (section 3, MAP-01, MAP-02, MAP-07, KSB-04,
// KSB-05) and Kalam IP contract 3 (C1.2, C1.5', C1.6, C1.8, C2, C9).
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/ksb_decoder/decoder_views.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <sstream>
#include <stdexcept>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace D = kalam::ip::ksb_decoder;

namespace {

const sc_time T(10, SC_NS);
const sc_time SLAVE_DELAY(3, SC_NS); // what a stub slave adds, to prove the decoder passes it back
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false}, HOLD{true, true, false};
using cat = kalam::access_status::category;
constexpr std::uint32_t CALLER = 0xA3A2A1A0; // the caller's buffer before each access

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }

scripted_control make_frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST, no_cycle - 1);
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

// A slave that records what reaches it and answers with a configured response and status.
struct stub final : sc_module {
    tlm_utils::simple_target_socket<stub, 32> socket{"socket"};
    struct seen {
        bool read;
        std::uint64_t address;
        unsigned length;
    };
    std::vector<seen> log;
    std::vector<std::uint64_t> dbg;
    std::uint32_t rdata = 0;
    tlm::tlm_response_status reply = tlm::TLM_OK_RESPONSE;
    cat result = cat::ok;
    std::string code;

    stub(sc_module_name n, std::uint32_t value) : sc_module(n), rdata(value) {
        socket.register_b_transport(this, &stub::b_transport);
        socket.register_transport_dbg(this, &stub::transport_dbg);
    }
    void b_transport(tlm::tlm_generic_payload& gp, sc_time& delay) {
        log.push_back({gp.is_read(), gp.get_address(), gp.get_data_length()});
        if (gp.is_read())
            for (unsigned i = 0; i < gp.get_data_length(); ++i)
                gp.get_data_ptr()[i] = (rdata >> (8 * i)) & 0xff;
        kalam::access_status* st = nullptr;
        gp.get_extension(st);
        if (st) {
            st->result = result;
            st->code = code;
        }
        gp.set_response_status(reply);
        delay += SLAVE_DELAY;
    }
    unsigned int transport_dbg(tlm::tlm_generic_payload& gp) {
        dbg.push_back(gp.get_address());
        if (gp.is_read())
            for (unsigned i = 0; i < gp.get_data_length(); ++i)
                gp.get_data_ptr()[i] = (rdata >> (8 * i)) & 0xff;
        return gp.get_data_length();
    }
};

// One access as the LSU makes it, with what came back, including the payload's address.
struct outcome {
    tlm::tlm_response_status response;
    std::uint32_t data;
    kalam::access_status status;
    std::uint64_t address_after;
    sc_time delay_after;
};

outcome send(initiator& cpu, tlm::tlm_command cmd, std::uint64_t address, std::uint32_t v,
             unsigned len = 4, sc_time delay = SC_ZERO_TIME) {
    tlm::tlm_generic_payload gp;
    unsigned char data[4];
    for (unsigned i = 0; i < 4; ++i) data[i] = (v >> (8 * i)) & 0xff;
    kalam::access_status st;
    gp.set_command(cmd);
    gp.set_address(address);
    gp.set_data_ptr(data);
    gp.set_data_length(len);
    gp.set_streaming_width(len);
    gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
    gp.set_extension(&st);
    cpu.socket->b_transport(gp, delay);
    gp.clear_extension(&st);
    std::uint32_t r = 0;
    for (unsigned i = 0; i < 4; ++i) r |= std::uint32_t(data[i]) << (8 * i);
    return {gp.get_response_status(), r, st, gp.get_address(), delay};
}

outcome rd(initiator& cpu, std::uint64_t a, unsigned len = 4, sc_time d = SC_ZERO_TIME) {
    return send(cpu, tlm::TLM_READ_COMMAND, a, CALLER, len, d);
}
outcome wr(initiator& cpu, std::uint64_t a, std::uint32_t v, unsigned len = 4) {
    return send(cpu, tlm::TLM_WRITE_COMMAND, a, v, len);
}

struct dbg_outcome {
    unsigned bytes;
    std::uint32_t data;
    std::uint64_t address_after;
};

dbg_outcome dbg(initiator& cpu, tlm::tlm_command cmd, std::uint64_t address, std::uint32_t v) {
    tlm::tlm_generic_payload gp;
    unsigned char data[4];
    for (unsigned i = 0; i < 4; ++i) data[i] = (v >> (8 * i)) & 0xff;
    gp.set_command(cmd);
    gp.set_address(address);
    gp.set_data_ptr(data);
    gp.set_data_length(4);
    gp.set_streaming_width(4);
    const unsigned n = cpu.socket->transport_dbg(gp);
    std::uint32_t r = 0;
    for (unsigned i = 0; i < 4; ++i) r |= std::uint32_t(data[i]) << (8 * i);
    return {n, r, gp.get_address()};
}

// The test chip: DMEM of 256 bytes, GPIO at slot 0, counters at slot 1, simctl at slot 15.
const std::vector<unsigned> SLOTS{0, 1, 15};

// Stubs for every slave of the test chip, bound to a decoder view.
struct slaves {
    stub dmem{"dmem", 0x11111111}, s0{"s0", 0x00000000}, s1{"s1", 0x22222222},
        s15{"s15", 0xF0F0F0F0};
    template <typename View>
    void bind(View& v) {
        v.dmem().bind(dmem.socket);
        v.slot(0).bind(s0.socket);
        v.slot(1).bind(s1.socket);
        v.slot(15).bind(s15.socket);
    }
    std::size_t routed() const {
        return dmem.log.size() + s0.log.size() + s1.log.size() + s15.log.size();
    }
};

// The routing and unmapped script, shared by both rungs. `next` moves to a new cycle, so that
// each of the decoder's own answers is the only access in its cycle (KSB-04).
struct script_results {
    std::vector<outcome> routed, unmapped;
    outcome wide{}, misaligned{}, decoupled{};
    dbg_outcome dbg_slot{}, dbg_unmapped{}, dbg_dmem_write{}, dbg_imem_write{}, dbg_wide{};
    bool unoccupied_slot_threw = false;
};

template <typename Next>
void route_script(initiator& cpu, slaves& s, script_results& out, Next next) {
    s.s1.reply = tlm::TLM_GENERIC_ERROR_RESPONSE; // a slave's non-success comes back unchanged
    s.s1.result = cat::blocked;
    s.s1.code = "slave-code";
    // MAP-01: one slave each, at the window offset.
    out.routed.push_back(rd(cpu, 0x10000040));
    out.routed.push_back(rd(cpu, 0x1ABCDE44));
    out.routed.push_back(wr(cpu, 0x20000004, 0x55));
    out.routed.push_back(rd(cpu, 0x2FFFF004));
    out.routed.push_back(rd(cpu, 0x20000108));
    out.routed.push_back(rd(cpu, 0x20000F00));
    out.routed.push_back(rd(cpu, 0x21234FFC));
    // MAP-02 and MAP-07: the decoder's own answers, each in its own cycle.
    const std::vector<std::pair<std::uint64_t, unsigned>> loads{
        {0x00000000, 4}, {0x0FFFFFFC, 4}, {0x20000600, 4}, {0x30000001, 1}, {0x20000E02, 2}};
    for (const auto& [a, len] : loads) {
        next();
        out.unmapped.push_back(rd(cpu, a, len));
    }
    next();
    out.unmapped.push_back(wr(cpu, 0x00000040, 0xDEADBEEF));
    next();
    out.unmapped.push_back(wr(cpu, 0xFFFFFFFC, 0x12345678));
    next();
    out.unmapped.push_back(rd(cpu, 0x00000040)); // the store above had no effect
    next();
    out.misaligned = rd(cpu, 0x30000002);
    next();
    out.wide = rd(cpu, 0x110000000ull); // not a KSB address: never folded into DMEM offset 0
    out.decoupled = rd(cpu, 0x10000000, 4, SC_ZERO_TIME + T * 0.5);
    out.dbg_slot = dbg(cpu, tlm::TLM_READ_COMMAND, 0x20000108, CALLER);
    out.dbg_unmapped = dbg(cpu, tlm::TLM_READ_COMMAND, 0x30000000, CALLER);
    out.dbg_dmem_write = dbg(cpu, tlm::TLM_WRITE_COMMAND, 0x10000110, 0xCAFE);
    out.dbg_imem_write = dbg(cpu, tlm::TLM_WRITE_COMMAND, 0x00000000, 0x13);
    out.dbg_wide = dbg(cpu, tlm::TLM_READ_COMMAND, 0x110000010ull, CALLER);
}

struct route_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<D::lt> dec;
    slaves s;
    initiator cpu{"cpu"};
    script_results out;
    explicit route_lt(sc_module_name n) : sc_module(n) {
        dec = std::make_unique<D::lt>("decoder", manifest_identity(), frame, faults, T,
                                      D::address_map(256, SLOTS));
        s.bind(*dec);
        cpu.socket.bind(dec->ksb());
        try {
            dec->slot(6);
        } catch (const std::out_of_range&) {
            out.unoccupied_slot_threw = true;
        }
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(2));
        route_script(cpu, s, out, [] { sc_core::wait(T); });
    }
};

struct route_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<D::ut> dec;
    slaves s;
    initiator cpu{"cpu"};
    script_results out;
    explicit route_ut(sc_module_name n) : sc_module(n) {
        dec = std::make_unique<D::ut>("decoder", manifest_identity(), faults,
                                      D::address_map(256, SLOTS));
        s.bind(*dec);
        cpu.socket.bind(dec->ksb());
        try {
            dec->slot(6);
        } catch (const std::out_of_range&) {
            out.unoccupied_slot_threw = true;
        }
        SC_THREAD(script);
    }
    void script() {
        dec->reset();
        route_script(cpu, s, out, [] {}); // UT: each access is its own step
    }
};

// K2 admission of the decoder's own answers; routed accesses are the slave's to admit.
struct admission_lt final : sc_module {
    // Reset at edge 1, run, boot_hold from cycle 4, reset again from cycle 7, run from 10.
    scripted_control frame{make_frame({{1, RUN}, {4, HOLD}, {7, RST}, {10, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<D::lt> dec;
    slaves s;
    initiator cpu{"cpu"};
    outcome before{}, held{}, held_routed{}, in_reset{}, running{}, second{};
    explicit admission_lt(sc_module_name n) : sc_module(n) {
        dec = std::make_unique<D::lt>("decoder", manifest_identity(), frame, faults, T,
                                      D::address_map(256, SLOTS));
        s.bind(*dec);
        cpu.socket.bind(dec->ksb());
        SC_THREAD(script);
    }
    void script() {
        before = rd(cpu, 0x30000000);
        wait_until(at_edge(5));
        held = rd(cpu, 0x30000000);
        held_routed = rd(cpu, 0x20000000);
        wait_until(at_edge(8));
        in_reset = wr(cpu, 0x00000000, 1);
        wait_until(at_edge(11));
        running = rd(cpu, 0x30000000);
        second = rd(cpu, 0x30000004);
    }
};

struct admission_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<D::ut> dec;
    slaves s;
    initiator cpu{"cpu"};
    outcome before{}, running{}, held{}, released{};
    explicit admission_ut(sc_module_name n) : sc_module(n) {
        dec = std::make_unique<D::ut>("decoder", manifest_identity(), faults,
                                      D::address_map(4096, SLOTS));
        s.bind(*dec);
        cpu.socket.bind(dec->ksb());
        SC_THREAD(script);
    }
    void script() {
        before = rd(cpu, 0x30000000);
        dec->reset();
        running = rd(cpu, 0x30000000);
        dec->set_boot_hold(true);
        held = rd(cpu, 0x30000000);
        dec->set_boot_hold(false);
        released = wr(cpu, 0x30000000, 5);
    }
};

void check_script(const script_results& r, const slaves& s) {
    // Routed: the slave's data, response, status and delay come back; the address is restored.
    const std::vector<std::uint64_t> addresses{0x10000040, 0x1ABCDE44, 0x20000004, 0x2FFFF004,
                                               0x20000108, 0x20000F00, 0x21234FFC};
    CHECK_EQ(r.routed.size(), addresses.size());
    for (std::size_t k = 0; k < r.routed.size() && k < addresses.size(); ++k) {
        CHECK_EQ(r.routed[k].address_after, addresses[k]);
        CHECK(r.routed[k].delay_after == SLAVE_DELAY);
    }
    CHECK_EQ(r.routed[0].data, 0x11111111u);
    CHECK(r.routed[0].response == tlm::TLM_OK_RESPONSE);
    CHECK(r.routed[4].response == tlm::TLM_GENERIC_ERROR_RESPONSE);
    CHECK(r.routed[4].status.result == cat::blocked);
    CHECK_EQ(r.routed[4].status.code, std::string("slave-code"));
    CHECK_EQ(r.routed[4].data, 0x22222222u);
    CHECK_EQ(r.routed[5].data, 0xF0F0F0F0u);
    // KSB-05: each routed access reached exactly one slave, at the window offset.
    const std::vector<std::uint64_t> dmem_off{0x40, 0x44, 0x00}, s0_off{0x04, 0x04},
        s1_off{0x08}, s15_off{0x00, 0xFC};
    const auto offsets = [](const stub& st) {
        std::vector<std::uint64_t> v;
        for (const auto& e : st.log) v.push_back(e.address);
        return v;
    };
    CHECK(offsets(s.dmem) == dmem_off); // the third is the decoupled read
    CHECK(offsets(s.s0) == s0_off);
    CHECK(offsets(s.s1) == s1_off);
    CHECK(offsets(s.s15) == s15_off);
    CHECK_EQ(s.routed(), 8u);
    CHECK(!s.s0.log.empty() && !s.s0.log[0].read);
    // MAP-02, MAP-07: OK, typed ok, a load fills the access with zeros; no slave saw them.
    CHECK_EQ(r.unmapped.size(), 8u);
    const std::vector<std::uint32_t> want{0, 0, 0, CALLER & 0xFFFFFF00u, CALLER & 0xFFFF0000u,
                                          0xDEADBEEF, 0x12345678, 0};
    for (std::size_t k = 0; k < r.unmapped.size() && k < want.size(); ++k) {
        CHECK(r.unmapped[k].response == tlm::TLM_OK_RESPONSE);
        CHECK(r.unmapped[k].status.result == cat::ok);
        CHECK_EQ(r.unmapped[k].data, want[k]);
        CHECK(r.unmapped[k].delay_after == SC_ZERO_TIME); // the decoder adds no delay (C2)
    }
    CHECK_EQ(r.unmapped[0].address_after, 0x00000000u);
    CHECK_EQ(r.unmapped[2].address_after, 0x20000600u);
    // C1.5': malformed accesses are refused whole, and a wide address reaches no slave.
    for (const auto* b : {&r.misaligned, &r.wide}) {
        CHECK(b->response == tlm::TLM_ADDRESS_ERROR_RESPONSE);
        CHECK(b->status.result == cat::initiator_contract);
        CHECK_EQ(b->status.code, std::string("malformed-access"));
        CHECK_EQ(b->data, CALLER);
    }
    CHECK_EQ(r.wide.address_after, 0x110000000ull);
    // The initiator's own annotation is kept: the slave's delay is added to it, nothing else.
    CHECK(r.decoupled.delay_after == T * 0.5 + SLAVE_DELAY);
    // C1.6: debug transport is routed the same way; nothing to read where nothing is mapped.
    CHECK_EQ(r.dbg_slot.bytes, 4u);
    CHECK_EQ(r.dbg_slot.data, 0x22222222u);
    CHECK_EQ(r.dbg_slot.address_after, 0x20000108u);
    CHECK(s.s1.dbg == std::vector<std::uint64_t>({0x08}));
    CHECK_EQ(r.dbg_unmapped.bytes, 0u);
    CHECK_EQ(r.dbg_unmapped.data, CALLER);
    CHECK_EQ(r.dbg_dmem_write.bytes, 4u);
    CHECK(s.dmem.dbg == std::vector<std::uint64_t>({0x10}));
    CHECK_EQ(r.dbg_imem_write.bytes, 0u); // MAP-07 holds for the backdoor too
    CHECK_EQ(r.dbg_wide.bytes, 0u);       // a wide address is never folded into DMEM offset 0x10
    CHECK_EQ(r.dbg_wide.data, CALLER);
    CHECK_EQ(r.dbg_wide.address_after, 0x110000010ull);
    CHECK(r.unoccupied_slot_threw); // a slot the configuration leaves empty has no socket
}

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));

    route_lt rlt("rlt");
    route_ut rut("rut");
    admission_lt alt("alt");
    admission_ut aut("aut");
    sc_start(at_edge(50));

    add_case("MAP-01, KSB-05, C1.8: one slave per access, at its offset, its answer unchanged (LT)",
             [&] { check_script(rlt.out, rlt.s); });
    add_case("MAP-01, KSB-05, C1.8: one slave per access, at its offset, its answer unchanged (UT)",
             [&] { check_script(rut.out, rut.s); });
    add_case("MAP-02, MAP-07, C9: the decoder's own answers are counted as unmapped (LT, UT)", [&] {
        for (const auto* d : {static_cast<const view_base*>(rlt.dec.get()),
                              static_cast<const view_base*>(rut.dec.get())}) {
            const auto st = stats_of(*d);
            CHECK(has(st, "\"ip\":\"decoder\""));
            CHECK(has(st, "\"stats\":{\"reads\":6,\"writes\":2,"));
            CHECK(has(st, "\"register_reads\":{},\"register_writes\":{},"
                          "\"unmapped_reads\":6,\"unmapped_writes\":2}"));
            CHECK_EQ(d->eng().stats().contract_errors, 3u); // misaligned, wide, IMEM debug write
            CHECK_EQ(d->eng().stats().model_faults, 0u);
        }
        CHECK(has(stats_of(*rlt.dec), "\"rung\":\"lt\""));
        CHECK(has(stats_of(*rut.dec), "\"rung\":\"ut\""));
        CHECK(rlt.faults.first() && rlt.faults.first()->code == "malformed-access");
    });
    add_case("KSB-04, K2: the decoder's own answers are admitted like any IP's (LT)", [&] {
        CHECK_EQ(alt.before.status.code, std::string("access-before-reset"));
        CHECK_EQ(alt.held.status.code, std::string("access-during-boot-hold"));
        CHECK_EQ(alt.in_reset.status.code, std::string("access-during-reset"));
        for (const auto* o : {&alt.before, &alt.held, &alt.in_reset, &alt.second}) {
            CHECK(o->response == tlm::TLM_GENERIC_ERROR_RESPONSE);
            CHECK(o->status.result == cat::initiator_contract);
        }
        CHECK(alt.running.response == tlm::TLM_OK_RESPONSE);
        CHECK_EQ(alt.running.data, 0u);
        CHECK_EQ(alt.second.status.code, std::string("second-access-in-cycle"));
        // A routed access is the slave's to admit: the decoder forwards it whatever the frame.
        CHECK(alt.held_routed.response == tlm::TLM_OK_RESPONSE);
        CHECK_EQ(alt.s.s0.log.size(), 1u);
        CHECK_EQ(alt.dec->eng().stats().reads, 1u);
        CHECK_EQ(alt.faults.count(), 4u);
    });
    add_case("KSB-04, K2: the decoder's own answers are admitted like any IP's (UT)", [&] {
        CHECK_EQ(aut.before.status.code, std::string("access-before-reset"));
        CHECK(aut.running.response == tlm::TLM_OK_RESPONSE);
        CHECK_EQ(aut.running.data, 0u);
        CHECK_EQ(aut.held.status.code, std::string("access-during-boot-hold"));
        CHECK(aut.released.response == tlm::TLM_OK_RESPONSE);
        CHECK_EQ(aut.dec->eng().stats().reads, 1u);
        CHECK_EQ(aut.dec->eng().stats().writes, 1u);
        CHECK_EQ(aut.dec->map().dmem_bytes(), 4096u);
    });
    add_case("Configuration: the decoder has the common parameters and no refusal", [&] {
        CHECK(rlt.dec->refusals().empty());
        CHECK(rut.dec->refusals().empty());
        CHECK_EQ(rlt.dec->abstraction.get_value(), std::string("lt"));
        CHECK_EQ(rut.dec->abstraction.get_value(), std::string("ut"));
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
