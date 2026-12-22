// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views_test.cpp
// Created     : 2026-11-14
// Description : Counters untimed and loosely timed views.
// =============================================================================
// Counters UT and LT views: LT access timing with and without temporal decoupling, settle at the
// edge that closes an EXIT store (T12, CORE-13), the CNT-05 latch retention over TLM, UT
// retirement and its declared deviation, UT vs LT equivalence, parameters, statistics.
// Expected values are typed by hand from Spec v1.2.1 (CNT-01..CNT-06, CORE-11, CORE-13, RST-02).
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/counters/counters_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <algorithm>
#include <memory>
#include <sstream>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace D = kalam::regs::generated;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RET{true, false, true}, RST{false, false, false},
    HOLD{true, true, false};
constexpr std::uint32_t CYCLE_LO = 0x00, CYCLE_HI = 0x04, INSTRET_LO = 0x08, INSTRET_HI = 0x0C;
constexpr std::uint64_t TWO32 = std::uint64_t{1} << 32;
using cat = kalam::access_status::category;

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }

scripted_control make_frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST);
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

struct lt_bench : sc_module {
    scripted_control frame;
    sticky_fault_sink faults;
    std::unique_ptr<counters::lt> cnt0;
    initiator cpu{"cpu"};
    lt_bench(sc_module_name n, scripted_control f) : sc_module(n), frame(std::move(f)) {
        cnt0 = std::make_unique<counters::lt>("cnt0", D::soc_cnt0, manifest_identity(), frame,
                                              faults, T);
        cpu.socket.bind(cnt0->socket);
    }
};

struct ut_bench : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<counters::ut> cnt0;
    initiator cpu{"cpu"};
    explicit ut_bench(sc_module_name n) : sc_module(n) {
        cnt0 = std::make_unique<counters::ut>("cnt0", D::soc_cnt0, manifest_identity(), faults);
        cpu.socket.bind(cnt0->socket);
    }
    initiator::result rd(std::uint32_t off) {
        return cpu.access(tlm::TLM_READ_COMMAND, off, 0, SC_ZERO_TIME);
    }
};

// Retirements close cycles 1..49; the core halts from cycle 50 and CYCLE keeps counting.
scripted_control retire_then_halt() { return make_frame({{1, RET}, {50, RUN}}); }

// LT, temporally decoupled: every access is made at time 0 with its annotated delay.
struct decoupled final : lt_bench {
    std::vector<std::uint32_t> v;
    explicit decoupled(sc_module_name n) : lt_bench(n, retire_then_halt()) { SC_THREAD(script); }
    void script() {
        v.push_back(cpu.read(CYCLE_LO, at_edge(100)));
        v.push_back(cpu.read(CYCLE_HI, at_edge(101)));
        v.push_back(cpu.read(INSTRET_LO, at_edge(102)));
        v.push_back(cpu.read(INSTRET_HI, at_edge(103)));
    }
};

// LT, synchronised: the same accesses after waiting until each edge.
struct synced final : lt_bench {
    std::vector<std::uint32_t> v;
    explicit synced(sc_module_name n) : lt_bench(n, retire_then_halt()) { SC_THREAD(script); }
    void script() {
        const std::uint32_t offs[] = {CYCLE_LO, CYCLE_HI, INSTRET_LO, INSTRET_HI};
        for (std::uint64_t i = 0; i < 4; ++i) {
            wait_until(at_edge(100 + i));
            v.push_back(cpu.read(offs[i]));
        }
    }
};

// An EXIT store retires in cycle 30; settle at edge 31 must show its increments (CORE-13).
struct exit_bench final : lt_bench {
    std::uint64_t cycle_at_30 = 0, instret_at_30 = 0, cycle_at_31 = 0, instret_at_31 = 0;
    explicit exit_bench(sc_module_name n)
        : lt_bench(n, make_frame({{1, RUN}, {30, RET}, {31, RUN}})) {
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(30));
        cnt0->settle();
        cycle_at_30 = cnt0->functional_core().cycle().value;
        instret_at_30 = cnt0->functional_core().instret().value;
        cnt0->settle(at_edge(31));
        cycle_at_31 = cnt0->functional_core().cycle().value;
        instret_at_31 = cnt0->functional_core().instret().value;
    }
};

// CNT-05 over TLM: a latched half, a boot_hold reload, then HI before a new LO.
struct q2_bench final : lt_bench {
    static constexpr auto hold = TWO32 + 10;
    initiator::result retained{}, write_ro{};
    std::uint32_t lo = 0, hi_after_lo = 0;
    explicit q2_bench(sc_module_name n)
        : lt_bench(n, make_frame({{1, RUN}, {hold, HOLD}, {hold + 2, RUN}})) {
        SC_THREAD(script);
    }
    void script() {
        cpu.read(CYCLE_LO, at_edge(TWO32 + 5));
        retained = cpu.access(tlm::TLM_READ_COMMAND, CYCLE_HI, 0, at_edge(hold + 3));
        write_ro = cpu.access(tlm::TLM_WRITE_COMMAND, CYCLE_LO, 0x55, at_edge(hold + 4));
        lo = cpu.read(CYCLE_LO, at_edge(hold + 5));
        hi_after_lo = cpu.read(CYCLE_HI, at_edge(hold + 6));
    }
};

// UT, the declared abstraction: CYCLE counts retired instructions.
struct ut_counting final : ut_bench {
    std::vector<std::uint32_t> v;
    std::vector<std::string> deviations_after_first_read;
    explicit ut_counting(sc_module_name n) : ut_bench(n) { SC_THREAD(script); }
    void script() {
        cnt0->reset();
        v.push_back(rd(CYCLE_LO).data); // 0
        deviations_after_first_read = cnt0->deviations();
        cnt0->retired(5);
        v.push_back(rd(CYCLE_LO).data);   // 5
        v.push_back(rd(INSTRET_LO).data); // 5
        v.push_back(rd(CYCLE_LO).data);   // accesses count nothing: still 5
        cnt0->set_boot_hold(true);
        v.push_back(static_cast<std::uint32_t>(cnt0->functional_core().cycle().value)); // 0
        cnt0->set_boot_hold(false);
        cnt0->retired(2);
        v.push_back(rd(CYCLE_LO).data);   // 2
        v.push_back(rd(INSTRET_LO).data); // 2
    }
};

struct ut_instret_only final : ut_bench {
    std::uint32_t v = 0;
    explicit ut_instret_only(sc_module_name n) : ut_bench(n) { SC_THREAD(script); }
    void script() {
        cnt0->reset();
        cnt0->retired(3);
        v = rd(INSTRET_LO).data;
    }
};

struct ut_q2 final : ut_bench {
    std::uint32_t lo = 0, hi = 0;
    initiator::result retained{};
    explicit ut_q2(sc_module_name n) : ut_bench(n) { SC_THREAD(script); }
    void script() {
        cnt0->reset();
        cnt0->retired(TWO32 + 3);
        lo = rd(INSTRET_LO).data;
        hi = rd(INSTRET_HI).data;
        cnt0->set_boot_hold(true);
        cnt0->set_boot_hold(false);
        retained = rd(INSTRET_HI);
    }
};

struct ut_misuse final : ut_bench {
    std::string before_reset, during_hold;
    std::uint64_t instret_after = 99;
    explicit ut_misuse(sc_module_name n) : ut_bench(n) { SC_THREAD(script); }
    void script() {
        cnt0->retired(1);
        before_reset = faults.first() ? faults.first()->code : "";
        cnt0->reset();
        cnt0->set_boot_hold(true);
        cnt0->retired(4);
        cnt0->set_boot_hold(false);
        instret_after = cnt0->functional_core().instret().value;
    }
};

// UT vs LT: the same seven retirements, interleaved with halted LT clocks.
struct lt_seven final : lt_bench {
    std::uint32_t instret = 0, cycle = 0;
    explicit lt_seven(sc_module_name n)
        : lt_bench(n, make_frame({{1, RET}, {4, RUN}, {9, RET}, {13, RUN}})) {
        SC_THREAD(script);
    }
    void script() {
        instret = cpu.read(INSTRET_LO, at_edge(40));
        cycle = cpu.read(CYCLE_LO, at_edge(41));
    }
};
struct ut_seven final : ut_bench {
    std::uint32_t instret = 0, cycle = 0;
    explicit ut_seven(sc_module_name n) : ut_bench(n) { SC_THREAD(script); }
    void script() {
        cnt0->reset();
        cnt0->retired(3);
        cnt0->retired(4);
        instret = rd(INSTRET_LO).data;
        cycle = rd(CYCLE_LO).data;
    }
};

// UT, one retirement at a time, as the platform reports them.
struct ut_long final : ut_bench {
    static constexpr std::uint64_t n = 2000;
    std::size_t most_after_n = 0, most_after_2n = 0;
    std::uint32_t instret = 0;
    explicit ut_long(sc_module_name name) : ut_bench(name) { SC_THREAD(script); }
    void script() {
        cnt0->reset();
        most_after_n = most(n);
        most_after_2n = std::max(most_after_n, most(n));
        instret = rd(INSTRET_LO).data;
    }
    std::size_t most(std::uint64_t steps) {
        std::size_t m = 0;
        for (std::uint64_t i = 0; i < steps; ++i) {
            cnt0->retired(1);
            m = std::max(m, cnt0->control_changes());
        }
        return m;
    }
};

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
    broker.set_preset_cci_value("lt_bad.cnt0.high_half_latch", cci::cci_value(false));
    broker.set_preset_cci_value("ut_bad.cnt0.high_half_latch", cci::cci_value(false));

    decoupled dec("dec");
    synced syn("syn");
    exit_bench ex("ex");
    q2_bench q2("q2");
    ut_counting utc("utc");
    ut_instret_only uti("uti");
    ut_q2 utq("utq");
    ut_misuse utm("utm");
    lt_seven l7("l7");
    ut_seven u7("u7");
    ut_long ul("ul");
    lt_bench lt_bad("lt_bad", make_frame({{1, RUN}}));
    ut_bench ut_bad("ut_bad");
    sc_start(at_edge(200));

    add_case("LT CNT-01, CNT-02: an access belongs to the cycle of its annotated time", [&] {
        const std::vector<std::uint32_t> want{99, 0, 49, 0};
        CHECK(dec.v == want);
        CHECK(syn.v == want);
        CHECK(!dec.faults.first());
        CHECK(!syn.faults.first());
    });
    add_case("T12 EXIT, CORE-13: settle at the closing edge shows both increments", [&] {
        CHECK_EQ(ex.cycle_at_30, 29u);
        CHECK_EQ(ex.instret_at_30, 0u);
        CHECK_EQ(ex.cycle_at_31, 30u);
        CHECK_EQ(ex.instret_at_31, 1u);
    });
    add_case("LT CNT-05: HI remains readable after boot_hold", [&] {
        CHECK(q2.retained.response == tlm::TLM_OK_RESPONSE);
        CHECK(q2.retained.status.result == cat::ok);
        CHECK_EQ(q2.retained.data, 1u);
        CHECK(q2.write_ro.response == tlm::TLM_OK_RESPONSE); // section 3: RO write ignored
        CHECK(q2.write_ro.status.result == cat::ok);
        CHECK_EQ(q2.lo, 3u);
        CHECK_EQ(q2.hi_after_lo, 0u);
        CHECK(!q2.faults.first());
        CHECK(has(stats_of(*q2.cnt0), "\"blocked_accesses\":0"));
    });
    add_case("UT A5: CYCLE and INSTRET count retirements; accesses count nothing", [&] {
        const std::vector<std::uint32_t> want{0, 5, 5, 5, 0, 2, 2};
        CHECK(utc.v == want);
        CHECK(!utc.faults.first());
    });
    add_case("UT-CYCLE-IS-INSTRET is reported once, at the first CYCLE read", [&] {
        const std::vector<std::string> one{"UT-CYCLE-IS-INSTRET"};
        CHECK(utc.deviations_after_first_read == one);
        CHECK(utc.cnt0->deviations() == one);
        CHECK(has(stats_of(*utc.cnt0), "\"deviations\":[\"UT-CYCLE-IS-INSTRET\"]"));
        CHECK_EQ(uti.v, 3u);
        CHECK(uti.cnt0->deviations().empty()); // INSTRET means the same at every rung
        CHECK(dec.cnt0->deviations().empty());  // LT counts every clock
    });
    add_case("UT CNT-05: HI remains readable after boot_hold", [&] {
        CHECK_EQ(utq.lo, 3u);
        CHECK_EQ(utq.hi, 1u);
        CHECK(utq.retained.response == tlm::TLM_OK_RESPONSE);
        CHECK(utq.retained.status.result == cat::ok);
        CHECK_EQ(utq.retained.data, 1u);
    });
    add_case("UT: a retirement before reset or under boot_hold is a model fault and counts nothing",
             [&] {
                 CHECK_EQ(utm.before_reset, std::string("retirement-outside-run"));
                 CHECK(utm.faults.first() && utm.faults.first()->kind == fault_kind::model_fault);
                 CHECK_EQ(utm.instret_after, 0u);
                 CHECK(has(stats_of(*utm.cnt0), "\"model_faults\":2"));
             });
    add_case("T7 UT vs LT: the same retirements give the same INSTRET; CYCLE differs as declared",
             [&] {
                 CHECK_EQ(l7.instret, 7u);
                 CHECK_EQ(u7.instret, 7u);
                 CHECK_EQ(l7.cycle, 40u);
                 CHECK_EQ(u7.cycle, 7u);
             });
    add_case("T8 high_half_latch = false is refused on both views", [&] {
        for (const view_base* v : {static_cast<const view_base*>(lt_bad.cnt0.get()),
                                   static_cast<const view_base*>(ut_bad.cnt0.get())}) {
            CHECK_EQ(v->refusals().size(), 1u);
            if (!v->refusals().empty())
                CHECK(v->refusals()[0].find("high_half_latch") != std::string::npos);
        }
        CHECK(dec.cnt0->refusals().empty());
        CHECK(utc.cnt0->refusals().empty());
    });
    add_case("T8 C5.5: parameters are locked after elaboration", [&] {
        auto h = broker.get_param_handle("dec.cnt0.high_half_latch");
        CHECK(h.is_valid());
        if (!h.is_valid()) return;
        CHECK(h.is_locked());
        CHECK(!h.unlock());
        h.set_cci_value(cci::cci_value(false));
        CHECK(dec.cnt0->counters_params.high_half_latch.get_value());
    });
    add_case("T9 statistics carry the rung, identity and per-register counts", [&] {
        const auto s = stats_of(*dec.cnt0);
        CHECK(has(s, "\"ip\":\"counters\""));
        CHECK(has(s, "\"rung\":\"lt\""));
        CHECK(has(s, "\"config\":\"spec-default\""));
        CHECK(has(s, "\"register_reads\":{\"CYCLE_LO\":1,\"CYCLE_HI\":1,\"INSTRET_LO\":1,"
                     "\"INSTRET_HI\":1}"));
        CHECK(has(stats_of(*utc.cnt0), "\"rung\":\"ut\""));
    });
    add_case("UT: the control changes kept do not grow with the run", [&] {
        CHECK_EQ(ul.instret, static_cast<std::uint32_t>(2 * ut_long::n));
        CHECK(ul.most_after_n <= 4u); // every lookup walks this list
        CHECK_EQ(ul.most_after_2n, ul.most_after_n);
        CHECK(!ul.faults.first());
    });
    add_case("A control frame that forgets old changes answers as before", [&] {
        auto whole = make_frame({{1, RUN}, {5, RET}, {6, RUN}, {9, RET}, {10, RUN}});
        auto kept = whole;
        for (std::uint64_t from = 0; from <= 12; ++from) {
            kept.forget_before(from);
            for (std::uint64_t c = from; c <= 14; ++c) {
                CHECK(kept.at(c) == whole.at(c));
                CHECK_EQ(kept.constant_through(c), whole.constant_through(c));
            }
        }
        CHECK_EQ(kept.changes(), std::size_t{1});
        bool refused = false;
        try { kept.at(3); } catch (const std::logic_error&) { refused = true; }
        CHECK(refused);
    });
    add_case("CCI presets were all consumed", [&] {
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
