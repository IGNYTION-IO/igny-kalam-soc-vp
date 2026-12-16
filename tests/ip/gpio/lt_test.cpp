// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : lt_test.cpp
// Created     : 2026-11-14
// Description : GPIO loosely timed view: edge order, outputs and readback.
// =============================================================================
// GPIO loosely timed view: edge order with both process orders (T10, pins and readback), output
// chronology and drain (T12), reset with no later access, a fault raised in the wake callback
// (R8' k), TLM responses and the typed status (C1.5', C8'), statistics and trace (T9).
#include "gpio_bench.hpp"

#include <kalam/ip/gpio/gpio_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <cstring>
#include <memory>
#include <sstream>
#include <tuple>

using namespace sc_core;
using namespace kalam::ip;
namespace D = kalam::regs::generated;
using kalam::test::initiator;
using kalam::test::out_seq;
using kalam::test::pin_log;
using kalam::test::wait_until;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false};
constexpr std::uint32_t OUT = 0x00, OE = 0x04, IN = 0x08, OUT_TGL = 0x14;

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }


// One GPIO instance with its frame, fault sink, device and initiator.
struct bench : sc_module {
    scripted_control frame;
    sticky_fault_sink faults;
    pin_log pins;
    std::unique_ptr<gpio::lt> gpio0;
    initiator cpu{"cpu"};
    bench(sc_module_name n, scripted_control f) : sc_module(n), frame(std::move(f)) {
        gpio0 = std::make_unique<gpio::lt>("gpio0", D::soc_gpio0, kalam::test::manifest_identity(),
                                           frame, faults, T);
        gpio0->pins_out(pins);
        cpu.socket.bind(gpio0->socket);
    }
};

scripted_control reset_then_run() {
    scripted_control f(RST);
    f.set_from(1, RUN);
    return f;
}

// ---- T10: Traces A, B, D, E with both process registration orders --------------------------

struct order_bench final : bench {
    bool clock_first;
    bool access_seen_by_clock_at_60 = false;
    bool access_done_at_60 = false;
    std::vector<std::uint32_t> reads;

    order_bench(sc_module_name n, bool clock_first_)
        : bench(n, reset_then_run()), clock_first(clock_first_) {
        if (clock_first) {
            SC_THREAD(clock);
            SC_THREAD(device);
            SC_THREAD(script);
        } else {
            SC_THREAD(script);
            SC_THREAD(device);
            SC_THREAD(clock);
        }
    }
    // Registration order alone does not fix the kernel's run order, so the process that must run
    // second at a shared time waits one delta cycle. Each order is then certain, and checked.
    void second_if(bool late) {
        if (late) wait(SC_ZERO_TIME);
    }
    void at_time(const sc_time& t) { // initiator or device
        wait_until(t);
        second_if(clock_first);
    }
    // The IP's clock process: settles the view at every edge.
    void clock() {
        for (std::uint64_t k = 1; k <= 30; ++k) {
            wait_until(at_edge(k));
            second_if(!clock_first);
            if (k == 6) access_seen_by_clock_at_60 = access_done_at_60;
            gpio0->settle();
        }
    }
    void device() {
        at_time(at_edge(4) + T / 2); // Trace A: 0 -> 1 at t4 + T/2
        gpio0->pins_in->gpio_i(1, SC_ZERO_TIME);
        at_time(at_edge(10)); // Trace B: 1 -> 0 exactly at t10
        gpio0->pins_in->gpio_i(0, SC_ZERO_TIME);
        at_time(at_edge(19) + T / 2); // Trace D: sync1 at edge 20, sync2 at edge 21
        gpio0->pins_in->gpio_i(1, SC_ZERO_TIME);
    }
    void script() {
        at_time(at_edge(5));
        reads.push_back(cpu.read(IN)); // cycle 5: 0
        at_time(at_edge(6));
        reads.push_back(cpu.read(IN)); // Trace A, cycle 6: 1
        access_done_at_60 = true;
        at_time(at_edge(11));
        reads.push_back(cpu.read(IN)); // Trace B, cycle 11: still 1
        at_time(at_edge(12));
        reads.push_back(cpu.read(IN)); // cycle 12: 0
        at_time(at_edge(15));
        cpu.write(OUT, 0x5A); // Trace E
        at_time(at_edge(16));
        reads.push_back(cpu.read(OUT)); // 0x5A
        at_time(at_edge(20));
        cpu.write(OUT_TGL, 0x01); // Trace D
        at_time(at_edge(21));
        reads.push_back(cpu.read(IN)); // 1
        at_time(at_edge(22));
        reads.push_back(cpu.read(OUT)); // 0x5B
    }
};

// ---- T12: Trace F at a large and a one-cycle quantum; drain without a later access ----------

struct trace_f_bench final : bench {
    enum mode { large, one_cycle, drain };
    mode m;
    std::uint32_t final_read = 0xdead;
    trace_f_bench(sc_module_name n, mode m_) : bench(n, reset_then_run()), m(m_) {
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1)); // after the reset edge; the initiator's local cycle is 1
        if (m == one_cycle) {
            cpu.write(OUT, 1);
            wait(2 * T);
            cpu.write(OUT, 0);
            wait(2 * T);
            final_read = cpu.read(OUT);
        } else {
            cpu.write(OUT, 1);                 // cycle 1: commits at edge 2
            cpu.write(OUT, 0, 2 * T);          // cycle 3: commits at edge 4
            if (m == large) final_read = cpu.read(OUT, 4 * T); // cycle 5
        }
    }
};

// ---- T12: OUT = 1, then reset, and no later access ----------------------------

scripted_control reset_later() {
    scripted_control f(RST);
    f.set_from(1, RUN);
    f.set_from(5, RST); // reset applied at edges 6, 7, 8
    f.set_from(8, RUN);
    return f;
}

struct reset_bench final : bench {
    explicit reset_bench(sc_module_name n) : bench(n, reset_later()) { SC_THREAD(script); }
    void script() {
        wait_until(at_edge(1));
        cpu.write(OUT, 1);
    }
};

// ---- R8' k: a model fault raised in the wake callback, report actions set to ignore ---------

struct wake_fault_bench final : bench {
    explicit wake_fault_bench(sc_module_name n) : bench(n, reset_then_run()) {
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(OUT, 1); // pending for edge 2, wake armed at 2T
        // Replace it with the same operation from a stale epoch, as a broken model would.
        auto& e = gpio0->engine_for_test();
        engine::pending p;
        p.is_write = true;
        p.plan = gpio0->functional_core().registers().plan_write(0, 1, e.epoch() - 1, 2);
        p.edge = 2;
        p.epoch = e.epoch() - 1;
        p.admitted_cycle = 1;
        p.admitted_prev = RST;
        p.admitted_now = RUN;
        e.inject_pending_for_test(p);
    }
};

// ---- C1.5', C8', T9: responses, typed status, debug transport, statistics and trace ----------

struct tlm_bench final : bench {
    std::vector<initiator::result> results;
    unsigned dbg_read_bytes = 99, dbg_write_bytes = 99;
    std::uint32_t dbg_value = 0;
    explicit tlm_bench(sc_module_name n) : bench(n, reset_then_run()) { SC_THREAD(script); }
    void script() {
        // Kernel time stays 0; every access carries its own delay (large quantum).
        auto at = [](std::uint64_t c) { return at_edge(c); };
        results.push_back(cpu.access(tlm::TLM_READ_COMMAND, IN, 0, at(0)));      // 0 before reset
        results.push_back(cpu.access(tlm::TLM_READ_COMMAND, IN, 0, at(1)));      // 1 ok
        results.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x18, 0, at(2)));    // 2 hole
        results.push_back(cpu.access(tlm::TLM_READ_COMMAND, OUT, 0, at(3), 1));  // 3 subword
        const unsigned char be[4] = {0xff, 0xff, 0xff, 0x00};
        results.push_back(cpu.access(tlm::TLM_WRITE_COMMAND, OUT, 0xFF, at(4), 4, be, 4)); // 4
        results.push_back(cpu.access(tlm::TLM_READ_COMMAND, 0x02, 0, at(5)));    // 5 misaligned
        results.push_back(cpu.access(tlm::TLM_READ_COMMAND, OUT, 0, at(6), 4, nullptr, 0, 2)); // 6
        results.push_back(cpu.access(tlm::TLM_IGNORE_COMMAND, OUT, 0, at(7)));   // 7 ignore
        results.push_back(cpu.access(tlm::TLM_WRITE_COMMAND, OE, 0x81, at(8)));  // 8 ok
        results.push_back(cpu.access(tlm::TLM_WRITE_COMMAND, OE, 0x00, at(8)));  // 9 second
        results.push_back(cpu.access(tlm::TLM_READ_COMMAND, OE, 0, at(9)));      // 10 0x81
        wait(at(12));
        tlm::tlm_generic_payload gp;
        unsigned char data[4] = {};
        gp.set_command(tlm::TLM_READ_COMMAND);
        gp.set_address(OE);
        gp.set_data_ptr(data);
        gp.set_data_length(4);
        gp.set_streaming_width(4);
        dbg_read_bytes = cpu.socket->transport_dbg(gp);
        dbg_value = data[0];
        gp.set_command(tlm::TLM_WRITE_COMMAND);
        dbg_write_bytes = cpu.socket->transport_dbg(gp);
    }
};

using cat = kalam::access_status::category;

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
    broker.set_preset_cci_value("tlm.gpio0.trace_tx", cci::cci_value(true));
    // IPs report, the platform decides: here every IP report is ignored, so each check below
    // relies on the typed status, the statistics or the fault sink, never on a report.
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);

    order_bench order_a("order_a", true), order_b("order_b", false);
    trace_f_bench f_large("f_large", trace_f_bench::large);
    trace_f_bench f_one("f_one", trace_f_bench::one_cycle);
    trace_f_bench f_drain("f_drain", trace_f_bench::drain);
    reset_bench reset_late("reset_late");
    wake_fault_bench wake_fault("wake_fault");
    tlm_bench tlm("tlm");
    std::ostringstream trace;
    tlm.gpio0->set_trace_stream(&trace);

    sc_start(at_edge(40));

    kalam::test::add_case("T10 Traces A B D E: readback identical in both process orders", [&] {
        const std::vector<std::uint32_t> want{0, 1, 1, 0, 0x5A, 1, 0x5B};
        CHECK(order_a.reads == want);
        CHECK(order_b.reads == want);
        // Both orders really happened at t6.
        CHECK(order_a.access_seen_by_clock_at_60 != order_b.access_seen_by_clock_at_60);
    });
    kalam::test::add_case("T10 pins: the device sees the same records in both orders", [&] {
        const out_seq want{{SC_ZERO_TIME, 0}, {at_edge(16), 0x5A}, {at_edge(21), 0x5B}};
        CHECK(order_a.pins.out() == want);
        CHECK(order_b.pins.out() == want);
        CHECK(order_a.pins.seen == order_b.pins.seen);
        CHECK(order_a.faults.empty() && order_b.faults.empty());
    });
    kalam::test::add_case("T12 Trace F: identical full record sequence at both quantum sizes", [&] {
        const out_seq want{{SC_ZERO_TIME, 0}, {at_edge(2), 1}, {at_edge(4), 0}};
        CHECK(f_large.pins.out() == want);
        CHECK(f_one.pins.out() == want);
        CHECK(f_large.pins.seen == f_one.pins.seen);
        CHECK_EQ(f_large.final_read, 0u);
        CHECK_EQ(f_one.final_read, 0u);
    });
    kalam::test::add_case("T12 drain: the last write is delivered with no later access", [&] {
        const out_seq want{{SC_ZERO_TIME, 0}, {at_edge(2), 1}, {at_edge(4), 0}};
        CHECK(f_drain.pins.out() == want);
        CHECK_EQ(f_drain.gpio0->eng().applied(), 4u); // no settle was called after the run
    });
    kalam::test::add_case("T12 OUT = 1, then reset with no later access", [&] {
        const out_seq want{{SC_ZERO_TIME, 0}, {at_edge(2), 1}, {at_edge(6), 0}};
        CHECK(reset_late.pins.out() == want);
        CHECK(reset_late.faults.empty());
    });
    kalam::test::add_case("R8' k: a wake-callback model fault reaches the sticky sink", [&] {
        CHECK_EQ(wake_fault.faults.count(), 1u);
        CHECK(wake_fault.faults.first() &&
              wake_fault.faults.first()->kind == fault_kind::model_fault);
        CHECK(wake_fault.faults.first() &&
              wake_fault.faults.first()->code == std::string("stale-epoch"));
        CHECK(wake_fault.pins.out() == (out_seq{{SC_ZERO_TIME, 0}})); // never applied
    });
    kalam::test::add_case("C1.5' responses and the typed access_status", [&] {
        const auto& r = tlm.results;
        CHECK_EQ(r.size(), 11u);
        if (r.size() != 11) return;
        auto is = [&](std::size_t i, tlm::tlm_response_status s, cat c, const char* code) {
            CHECK(r[i].response == s);
            CHECK(r[i].status.result == c);
            if (code) CHECK_EQ(r[i].status.code, std::string(code));
        };
        is(0, tlm::TLM_GENERIC_ERROR_RESPONSE, cat::initiator_contract, "access-before-reset");
        is(1, tlm::TLM_OK_RESPONSE, cat::ok, "");
        is(2, tlm::TLM_OK_RESPONSE, cat::hole, "hole");
        is(3, tlm::TLM_GENERIC_ERROR_RESPONSE, cat::undefined, "undefined-subword");
        is(4, tlm::TLM_GENERIC_ERROR_RESPONSE, cat::undefined, "undefined-subword");
        is(5, tlm::TLM_ADDRESS_ERROR_RESPONSE, cat::initiator_contract, "malformed-access");
        is(6, tlm::TLM_BURST_ERROR_RESPONSE, cat::initiator_contract, "streaming-width");
        is(7, tlm::TLM_COMMAND_ERROR_RESPONSE, cat::initiator_contract, "ignore-command");
        is(8, tlm::TLM_OK_RESPONSE, cat::ok, "");
        is(9, tlm::TLM_GENERIC_ERROR_RESPONSE, cat::initiator_contract, "second-access-in-cycle");
        is(10, tlm::TLM_OK_RESPONSE, cat::ok, "");
        CHECK_EQ(r[10].data, 0x81u);
        CHECK_EQ(tlm.dbg_read_bytes, 4u);
        CHECK_EQ(tlm.dbg_value, 0x81u);
        CHECK_EQ(tlm.dbg_write_bytes, 0u);
        CHECK_EQ(tlm.faults.count(), 6u); // before reset, malformed x3, second, debug write
    });
    kalam::test::add_case("T9 statistics JSON and transaction trace", [&] {
        std::ostringstream js;
        tlm.gpio0->write_stats(js);
        const auto s = js.str();
        for (const char* want :
             {"{\"instance\":\"tlm.gpio0\",\"ip\":\"gpio\",\"rung\":\"lt\"",
              "\"config\":\"spec-default\",\"label\":\"Kalam v1.2.1\",\"config_sha256\":\"",
              "\",\"deviations\":[]", "\"reads\":2,\"writes\":1",
              "\"holes\":1", "\"undefined_accesses\":2", "\"contract_errors\":6",
              "\"model_faults\":0", "\"cancelled_by_reset\":0",
              "\"register_reads\":{\"OUT\":0,\"OE\":1,\"IN\":1,", "\"register_writes\":{\"OUT\":0,\"OE\":1,"})
            if (s.find(want) == std::string::npos) {
                CHECK(!"stats JSON is missing a field");
                std::fprintf(stderr, "  missing %s in %s\n", want, s.c_str());
            }
        // Debug reads never affect statistics (C1.6): the debug read above is not counted.
        CHECK(s.find("debug") == std::string::npos);
        const auto t = trace.str();
        CHECK(t.find("10ns 1 tlm.gpio0 R +0x08 IN 0x00000000 OK\n") != std::string::npos);
        CHECK(t.find("20ns 2 tlm.gpio0 R +0x18 - 0x00000000 OK hole\n") != std::string::npos);
        CHECK(t.find("80ns 8 tlm.gpio0 W +0x04 - 0x00000000 GENERIC_ERROR "
                     "second-access-in-cycle\n") != std::string::npos);
        if (t.find("10ns 1 tlm.gpio0") == std::string::npos) std::fprintf(stderr, "%s", t.c_str());
        // Instances without trace_tx write no trace.
        CHECK(!order_a.gpio0->trace_tx.get_value());
    });
    kalam::test::add_case("CCI presets were all consumed", [&] {
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    return kalam::test::run_all(argc > 1 ? argv[1] : "");
}
