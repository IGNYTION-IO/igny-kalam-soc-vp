// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views_test.cpp
// Created     : 2026-11-27
// Description : Simulation control untimed and loosely timed views.
// =============================================================================
// Simulation control UT and LT views over TLM: PUTC and EXIT reach the host ports at the edge of
// their store, with no later access (drain); EXIT is present once the platform settles that edge
// (the closing edge), in either process order; a store cancelled by reset reports nothing; an
// unbound exit port is refused. Expected values are typed by hand from Spec v1.2.1 (section 7
// simulation control table, SIM-01, CORE-13, section 3, MAP-03, KSB-04) and Kalam IP contract 3
// (C1.6, C8, C9, E6, K2, R4).
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/simctl/simctl_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <sstream>
#include <utility>
#include <vector>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace S = kalam::ip::simctl;
namespace D = kalam::regs::generated;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false};
using cat = kalam::access_status::category;
constexpr std::uint32_t PUTC = 0x00, EXIT = 0x04;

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

// The host side: what reaches it, and the time it takes effect.
using events = std::vector<std::pair<sc_time, std::uint32_t>>;
struct host final : S::console_if, S::exit_if {
    events chars, exits;
    void put_char(std::uint8_t c, const sc_time& d) override {
        chars.emplace_back(sc_time_stamp() + d, c);
    }
    void exit_request(std::uint32_t code, const sc_time& d) override {
        exits.emplace_back(sc_time_stamp() + d, code);
    }
};

// ---- LT: drain. The last character reaches the console with no later access or settle. -----

struct drain_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    host h;
    std::unique_ptr<S::lt> sim;
    initiator cpu{"cpu"};
    explicit drain_lt(sc_module_name n) : sc_module(n) {
        sim = std::make_unique<S::lt>("simctl0", D::soc_simctl0, manifest_identity(), frame,
                                      faults, T);
        sim->console(h);
        sim->exit_out(h);
        cpu.socket.bind(sim->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(2));
        cpu.write(PUTC, 'H'); // cycle 2, printed at edge 3
        wait(T);
        cpu.write(PUTC, 0xAB69); // 'i': only bits [7:0] are the character
        wait(T);
        cpu.write(PUTC, '\n');
    }
};

// ---- LT: the closing edge. A decoupled CPU stores EXIT ahead of kernel time, then synchronises
// at the store's commit edge (the platform's commit barrier) and settles every IP there. --------

struct closing_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    host h;
    std::unique_ptr<S::lt> sim;
    initiator cpu{"cpu"};
    bool settle_late; // settle one delta after the edge, so the view's own wake-up can run first
    std::size_t exits_before_edge = 99, exits_after_settle = 99;
    explicit closing_lt(sc_module_name n, bool late) : sc_module(n), settle_late(late) {
        sim = std::make_unique<S::lt>("simctl0", D::soc_simctl0, manifest_identity(), frame,
                                      faults, T);
        sim->console(h);
        sim->exit_out(h);
        cpu.socket.bind(sim->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PUTC, 'x', T * 1.5); // local time t2.5: cycle 2, printed at edge 3
        cpu.write(EXIT, 5, T * 2.5);   // local time t3.5: cycle 3, committed at edge 4
        wait_until(at_edge(3) + T / 2);
        exits_before_edge = h.exits.size();
        wait_until(at_edge(4));
        if (settle_late) wait(SC_ZERO_TIME);
        sim->settle(at_edge(4)); // the closing edge: every IP finishes it before stop
        exits_after_settle = h.exits.size();
    }
};

// ---- LT: a CPU without the barrier runs past EXIT; the record still carries its edge time. ---

struct ahead_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    host h;
    std::unique_ptr<S::lt> sim;
    initiator cpu{"cpu"};
    std::size_t exits_at_t1 = 99;
    explicit ahead_lt(sc_module_name n) : sc_module(n) {
        sim = std::make_unique<S::lt>("simctl0", D::soc_simctl0, manifest_identity(), frame,
                                      faults, T);
        sim->console(h);
        sim->exit_out(h);
        cpu.socket.bind(sim->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(EXIT, 9, T * 2.5);  // cycle 3, committed at edge 4
        cpu.write(PUTC, 'y', T * 4.5); // cycle 5: reaching it applies edge 4 while kernel is at t1
        exits_at_t1 = h.exits.size();
    }
};

// ---- LT: reset cancels a store admitted in its first cycle (R4); EXIT then still works. ------

struct reset_lt final : sc_module {
    // Run from 1; reset from cycle 5 (edge 6 resets); run from 8.
    scripted_control frame{make_frame({{1, RUN}, {5, RST}, {8, RUN}})};
    sticky_fault_sink faults;
    host h;
    std::unique_ptr<S::lt> sim;
    initiator cpu{"cpu"};
    tlm::tlm_response_status cancelled_response = tlm::TLM_INCOMPLETE_RESPONSE;
    explicit reset_lt(sc_module_name n) : sc_module(n) {
        sim = std::make_unique<S::lt>("simctl0", D::soc_simctl0, manifest_identity(), frame,
                                      faults, T);
        sim->console(h);
        sim->exit_out(h);
        cpu.socket.bind(sim->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(4));
        cpu.write(PUTC, 'a'); // edge 5: before the reset edge
        wait(T);
        cancelled_response = cpu.access(tlm::TLM_WRITE_COMMAND, EXIT, 7, SC_ZERO_TIME).response;
        wait_until(at_edge(9));
        cpu.write(EXIT, 2); // edge 10
    }
};

// ---- UT: each access is one step; the record is delivered before b_transport returns. -------

struct run_ut final : sc_module {
    sticky_fault_sink faults;
    host h;
    std::unique_ptr<S::ut> sim;
    initiator cpu{"cpu"};
    std::vector<std::size_t> chars_after_write;
    std::size_t exits_after_write = 99;
    std::uint32_t read_putc = 99, read_exit = 99;
    initiator::result byte_store{}, before_reset{};
    unsigned debug_write_bytes = 99;
    explicit run_ut(sc_module_name n) : sc_module(n) {
        sim = std::make_unique<S::ut>("simctl0", D::soc_simctl0, manifest_identity(), faults);
        sim->console(h);
        sim->exit_out(h);
        cpu.socket.bind(sim->socket);
        SC_THREAD(script);
    }
    void script() {
        before_reset = cpu.access(tlm::TLM_WRITE_COMMAND, EXIT, 1, SC_ZERO_TIME);
        sim->reset();
        cpu.write(PUTC, 'o');
        chars_after_write.push_back(h.chars.size());
        cpu.write(PUTC, 'k');
        chars_after_write.push_back(h.chars.size());
        read_putc = cpu.read(PUTC);
        read_exit = cpu.read(EXIT);
        const unsigned char be = 0xFF;
        byte_store = cpu.access(tlm::TLM_WRITE_COMMAND, PUTC, '!', SC_ZERO_TIME, 1, &be, 1);
        tlm::tlm_generic_payload gp;
        unsigned char data[4] = {'?', 0, 0, 0};
        gp.set_command(tlm::TLM_WRITE_COMMAND);
        gp.set_address(PUTC);
        gp.set_data_ptr(data);
        gp.set_data_length(4);
        gp.set_streaming_width(4);
        debug_write_bytes = cpu.socket->transport_dbg(gp);
        cpu.write(EXIT, 0);
        exits_after_write = h.exits.size();
    }
};

// ---- Composition: an EXIT nothing receives is refused at end of elaboration. ---------------

struct unbound final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    host h;
    std::unique_ptr<S::lt> lt_only_console;
    std::unique_ptr<S::ut> ut_nothing;
    explicit unbound(sc_module_name n) : sc_module(n) {
        lt_only_console = std::make_unique<S::lt>("lt0", D::soc_simctl0, manifest_identity(),
                                                  frame, faults, T);
        lt_only_console->console(h);
        ut_nothing = std::make_unique<S::ut>("ut0", D::soc_simctl0, manifest_identity(), faults);
    }
};

bool only_refusal_is_exit(const view_base& v) {
    return v.refusals().size() == 1 &&
           v.refusals().front().find("exit_out is unbound") != std::string::npos;
}

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));

    drain_lt drain("drain");
    closing_lt early("early", false), late("late", true);
    ahead_lt ahead("ahead");
    reset_lt rst("rst");
    run_ut ut("ut");
    unbound ub("ub");
    sc_start(at_edge(40));

    add_case("SIM-01, E6: each PUTC reaches the console at its edge, the last with no later access "
             "(LT)", [&] {
        CHECK(drain.h.chars == (events{{at_edge(3), 'H'}, {at_edge(4), 'i'}, {at_edge(5), '\n'}}));
        CHECK(drain.h.exits.empty());
        CHECK(drain.faults.empty());
        const auto st = stats_of(*drain.sim);
        CHECK(has(st, "\"ip\":\"simctl\""));
        CHECK(has(st, "\"rung\":\"lt\""));
        CHECK(has(st, "\"register_writes\":{\"PUTC\":3,\"EXIT\":0},\"characters\":3,"
                      "\"exit_requests\":0}"));
    });
    add_case("CORE-13, E6: EXIT is reported at its commit edge, and present once that edge is "
             "settled, in either process order (LT)", [&] {
        for (const auto* b : {&early, &late}) {
            CHECK(b->h.chars == (events{{at_edge(3), 'x'}}));
            CHECK(b->h.exits == (events{{at_edge(4), 5}}));
            CHECK_EQ(b->exits_before_edge, 0u);
            CHECK_EQ(b->exits_after_settle, 1u);
            CHECK_EQ(b->sim->exit_requests(), 1u);
            CHECK(b->faults.empty());
        }
        // Delivered ahead of kernel time, the delay still names the commit edge; the platform's
        // commit barrier is what keeps a CPU from running past it.
        CHECK_EQ(ahead.exits_at_t1, 1u);
        CHECK(ahead.h.exits == (events{{at_edge(4), 9}}));
        CHECK(ahead.h.chars == (events{{at_edge(6), 'y'}}));
        CHECK(ahead.faults.empty());
    });
    add_case("KSB-04, K2, R4: an EXIT in the first reset cycle is admitted, cancelled and never "
             "reported (LT)", [&] {
        CHECK(rst.cancelled_response == tlm::TLM_OK_RESPONSE);
        CHECK(rst.h.chars == (events{{at_edge(5), 'a'}}));
        CHECK(rst.h.exits == (events{{at_edge(10), 2}}));
        CHECK(rst.faults.empty());
        CHECK(has(stats_of(*rst.sim), "\"cancelled_by_reset\":1,"));
        CHECK(has(stats_of(*rst.sim), "\"characters\":1,\"exit_requests\":1}"));
    });
    add_case("SIM-01, section 3, MAP-03, C1.6: UT delivers within the store; WO reads 0; byte and "
             "debug stores do nothing", [&] {
        CHECK(ut.before_reset.response == tlm::TLM_GENERIC_ERROR_RESPONSE);
        CHECK_EQ(ut.before_reset.status.code, std::string("access-before-reset"));
        CHECK(ut.chars_after_write == (std::vector<std::size_t>{1, 2}));
        CHECK(ut.h.chars == (events{{SC_ZERO_TIME, 'o'}, {SC_ZERO_TIME, 'k'}}));
        CHECK_EQ(ut.read_putc, 0u);
        CHECK_EQ(ut.read_exit, 0u);
        CHECK(ut.byte_store.response == tlm::TLM_GENERIC_ERROR_RESPONSE);
        CHECK(ut.byte_store.status.result == cat::undefined);
        CHECK_EQ(ut.debug_write_bytes, 0u);
        CHECK_EQ(ut.exits_after_write, 1u);
        CHECK(ut.h.exits == (events{{SC_ZERO_TIME, 0}}));
        CHECK_EQ(ut.faults.count(), 2u); // the access before reset and the debug write
        CHECK(has(stats_of(*ut.sim), "\"rung\":\"ut\""));
        CHECK(has(stats_of(*ut.sim), "\"undefined_accesses\":1,"));
        CHECK(has(stats_of(*ut.sim), "\"characters\":2,\"exit_requests\":1}"));
    });
    add_case("C8: an unbound exit port is refused; bound views have no refusal", [&] {
        CHECK(only_refusal_is_exit(*ub.lt_only_console));
        CHECK(only_refusal_is_exit(*ub.ut_nothing));
        for (const view_base* v : {static_cast<const view_base*>(drain.sim.get()),
                                   static_cast<const view_base*>(early.sim.get()),
                                   static_cast<const view_base*>(rst.sim.get()),
                                   static_cast<const view_base*>(ut.sim.get())})
            CHECK(v->refusals().empty());
        CHECK_EQ(drain.sim->abstraction.get_value(), std::string("lt"));
        CHECK_EQ(ut.sim->abstraction.get_value(), std::string("ut"));
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
