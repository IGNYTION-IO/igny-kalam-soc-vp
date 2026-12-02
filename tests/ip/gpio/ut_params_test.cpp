// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : ut_params_test.cpp
// Created     : 2026-11-14
// Description : GPIO untimed view, UT/LT equivalence and parameters.
// =============================================================================
// GPIO untimed view (T6), cross-rung equivalence UT vs LT (T7) and parameters (T8).
#include "gpio_bench.hpp"

#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <memory>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace D = kalam::regs::generated;

namespace {

const sc_time T(10, SC_NS);
constexpr std::uint32_t OUT = 0x00, OE = 0x04, IN = 0x08, OUT_SET = 0x0C, OUT_CLR = 0x10,
                        OUT_TGL = 0x14;
using cat = kalam::access_status::category;

struct ut_bench : sc_module {
    sticky_fault_sink faults;
    pin_log pins;
    std::unique_ptr<gpio::ut> gpio0;
    initiator cpu{"cpu"};
    explicit ut_bench(sc_module_name n) : sc_module(n) {
        gpio0 = std::make_unique<gpio::ut>("gpio0", D::soc_gpio0, manifest_identity(), faults);
        gpio0->pins_out(pins);
        cpu.socket.bind(gpio0->socket);
    }
};

struct lt_bench : sc_module {
    scripted_control frame{ctrl_state{false, false, false}};
    sticky_fault_sink faults;
    pin_log pins;
    std::unique_ptr<gpio::lt> gpio0;
    initiator cpu{"cpu"};
    explicit lt_bench(sc_module_name n) : sc_module(n) {
        frame.set_from(1, ctrl_state{true, false, false});
        gpio0 = std::make_unique<gpio::lt>("gpio0", D::soc_gpio0, manifest_identity(), frame, faults,
                                           T);
        gpio0->pins_out(pins);
        cpu.socket.bind(gpio0->socket);
    }
};

// ---- T6: the UT view on its own ---------------------------------------------------------------

struct ut_lifecycle final : ut_bench {
    std::vector<initiator::result> r;
    explicit ut_lifecycle(sc_module_name n) : ut_bench(n) { SC_THREAD(script); }
    void script() {
        auto rd = [&](std::uint32_t off) {
            r.push_back(cpu.access(tlm::TLM_READ_COMMAND, off, 0, SC_ZERO_TIME));
        };
        auto wr = [&](std::uint32_t off, std::uint32_t v) {
            r.push_back(cpu.access(tlm::TLM_WRITE_COMMAND, off, v, SC_ZERO_TIME));
        };
        rd(OUT);          // 0: before reset
        gpio0->reset();
        wr(OUT, 0x0F);    // 1
        rd(OUT);          // 2: 0x0F at the next access
        wr(OUT_SET, 0xF0);// 3
        rd(OUT);          // 4: 0xFF
        gpio0->pins_in->gpio_i(0x5A, SC_ZERO_TIME);
        rd(IN);           // 5: 0x5A at the next access (UT-INPUT-LATENCY)
        gpio0->set_boot_hold(true);
        wr(OUT, 0x00);    // 6: refused, boot_hold applied and asserted
        gpio0->set_boot_hold(false);
        rd(OUT);          // 7: 0xFF, hold is not a reset
        gpio0->reset();
        rd(OUT);          // 8: 0
        rd(IN);           // 9: 0 (GPIO-02: synchroniser cleared)
        rd(IN);           // 10: 0x5A
        gpio0->pins_in->gpio_i(0x5A, SC_ZERO_TIME);
    }
};

// ---- T7: one access script on UT and on LT ---------------------------------------------------

struct op {
    enum kind { write, read, input } k;
    std::uint32_t off, value;
};
const std::vector<op> script_t7{
    {op::write, OUT, 0x0F}, {op::write, OUT_SET, 0xF0}, {op::write, OUT_TGL, 0x0F},
    {op::write, OE, 0xFF},  {op::input, 0, 0x5A},       {op::read, IN, 0},
    {op::write, OUT_CLR, 0xFF}, {op::read, OUT, 0},     {op::read, OE, 0},
    {op::write, 0x18, 0x1}, {op::read, 0x1C, 0},
};

struct t7_ut final : ut_bench {
    std::vector<std::uint32_t> reads;
    explicit t7_ut(sc_module_name n) : ut_bench(n) { SC_THREAD(run); }
    void run() {
        gpio0->reset();
        for (const auto& o : script_t7) {
            if (o.k == op::input) gpio0->pins_in->gpio_i(o.value, SC_ZERO_TIME);
            else if (o.k == op::write) cpu.write(o.off, o.value);
            else reads.push_back(cpu.read(o.off));
        }
    }
};

struct t7_lt final : lt_bench {
    std::vector<std::uint32_t> reads;
    explicit t7_lt(sc_module_name n) : lt_bench(n) { SC_THREAD(run); }
    void run() {
        wait(T); // after the reset edge
        for (const auto& o : script_t7) {
            if (o.k == op::input) {
                gpio0->pins_in->gpio_i(o.value, SC_ZERO_TIME);
                wait(3 * T); // GPIO-01: two cycles of synchroniser latency
                continue;
            }
            if (o.k == op::write) cpu.write(o.off, o.value);
            else reads.push_back(cpu.read(o.off));
            wait(T);
        }
        gpio0->settle();
    }
};

std::vector<std::pair<std::uint32_t, std::uint32_t>> stream(const pin_log& p) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> v;
    for (const auto& [t, port, value] : p.seen) v.emplace_back(port, value);
    return v;
}

std::uint32_t debug_word(initiator& cpu, std::uint32_t off, unsigned& bytes) {
    tlm::tlm_generic_payload gp;
    unsigned char d[4] = {};
    gp.set_command(tlm::TLM_READ_COMMAND);
    gp.set_address(off);
    gp.set_data_ptr(d);
    gp.set_data_length(4);
    gp.set_streaming_width(4);
    bytes = cpu.socket->transport_dbg(gp);
    return d[0] | d[1] << 8 | d[2] << 16 | std::uint32_t(d[3]) << 24;
}

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
    broker.set_preset_cci_value("p_width.gpio0.gpio_width", cci::cci_value(16u));
    broker.set_preset_cci_value("p_sync.gpio0.input_sync_stages", cci::cci_value(3u));
    broker.set_preset_cci_value("p_cx.gpio0.abstraction", cci::cci_value(std::string("cx")));
    broker.set_preset_cci_value("p_ut_as_lt.gpio0.abstraction", cci::cci_value(std::string("lt")));
    broker.set_preset_cci_value("p_rtl.gpio0.abstraction", cci::cci_value(std::string("rtl")));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);

    ut_lifecycle ut_life("ut_life");
    t7_ut ut7("ut7");
    t7_lt lt7("lt7");
    lt_bench p_ok("p_ok"), p_width("p_width"), p_sync("p_sync"), p_cx("p_cx"), p_rtl("p_rtl");
    ut_bench p_ut_ok("p_ut_ok"), p_ut_as_lt("p_ut_as_lt");
    lt_bench p_late("p_late");
    // C5.5: a value written after construction but before end of elaboration is validated too.
    broker.get_param_handle("p_late.gpio0.gpio_width").set_cci_value(cci::cci_value(16u));

    sc_start(T * 100.0);

    add_case("T6 UT lifecycle: before reset, effects at the next access, boot_hold, reset", [&] {
        const auto& r = ut_life.r;
        CHECK_EQ(r.size(), 11u);
        if (r.size() != 11) return;
        CHECK(r[0].response == tlm::TLM_GENERIC_ERROR_RESPONSE);
        CHECK(r[0].status.result == cat::initiator_contract);
        CHECK_EQ(r[0].status.code, std::string("access-before-reset"));
        CHECK_EQ(r[2].data, 0x0Fu);
        CHECK_EQ(r[4].data, 0xFFu);
        CHECK_EQ(r[5].data, 0x5Au);
        CHECK(r[6].response == tlm::TLM_GENERIC_ERROR_RESPONSE);
        CHECK_EQ(r[6].status.code, std::string("access-during-boot-hold"));
        CHECK_EQ(r[7].data, 0xFFu);
        CHECK_EQ(r[8].data, 0u);
        CHECK_EQ(r[9].data, 0u);
        CHECK_EQ(r[10].data, 0x5Au);
        for (std::size_t i : {1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 10u})
            CHECK(r[i].response == tlm::TLM_OK_RESPONSE);
        CHECK_EQ(ut_life.faults.count(), 2u);
        // Device stream at UT: every record is delivered with zero delay, in edge order.
        const std::vector<std::pair<std::uint32_t, std::uint32_t>> want{
            {0, 0}, {1, 0}, {0, 0x0F}, {0, 0xFF}, {0, 0}};
        CHECK(stream(ut_life.pins) == want);
        CHECK(ut_life.gpio0->deviations() == std::vector<std::string>{"UT-INPUT-LATENCY"});
    });
    add_case("T7 UT and LT agree on readback, idle state and device stream", [&] {
        CHECK(ut7.reads == lt7.reads);
        CHECK(ut7.reads == (std::vector<std::uint32_t>{0x5A, 0x00, 0xFF, 0x00}));
        CHECK(stream(ut7.pins) == stream(lt7.pins));
        for (const std::uint32_t off : {OUT, OE, IN}) {
            unsigned bu = 0, bl = 0;
            const auto vu = debug_word(ut7.cpu, off, bu), vl = debug_word(lt7.cpu, off, bl);
            CHECK_EQ(bu, 4u);
            CHECK_EQ(bl, 4u);
            CHECK_EQ(vu, vl);
        }
        // The one difference is declared and asserted, not tolerated.
        CHECK(ut7.gpio0->deviations() == std::vector<std::string>{"UT-INPUT-LATENCY"});
        CHECK(lt7.gpio0->deviations().empty());
        CHECK(ut7.faults.empty() && lt7.faults.empty());
    });
    add_case("T8 defaults accepted and parameter metadata recorded", [&] {
        CHECK(p_ok.gpio0->refusals().empty());
        CHECK(p_ut_ok.gpio0->refusals().empty());
        CHECK_EQ(p_ok.gpio0->gpio_params.gpio_width.get_value(), 8u);
        CHECK_EQ(p_ok.gpio0->gpio_params.input_sync_stages.get_value(), 2u);
        CHECK_EQ(p_ok.gpio0->abstraction.get_value(), std::string("lt"));
        CHECK_EQ(p_ut_ok.gpio0->abstraction.get_value(), std::string("ut"));
        CHECK_EQ(std::string(p_ok.gpio0->gpio_params.gpio_width.name()),
                 std::string("p_ok.gpio0.gpio_width"));
        const auto md = p_ok.gpio0->gpio_params.gpio_width.get_metadata();
        CHECK(md.has_entry("class") &&
              md.at("class").to_json().find("structural") != std::string::npos);
        const auto mb = p_ok.gpio0->gpio_params.input_sync_stages.get_metadata();
        CHECK(mb.has_entry("class") &&
              mb.at("class").to_json().find("behavioral") != std::string::npos);
        for (const char* key : {"class", "spec_ref", "rungs", "rtl", "soc_effect", "allowed"})
            CHECK(md.has_entry(key));
        const auto dump = p_ok.gpio0->config_lines();
        const std::vector<std::string> want_dump{
            "p_ok.gpio0.abstraction = \"lt\" (class sim, default \"lt\", unchanged)",
            "p_ok.gpio0.trace_tx = false (class sim, default false, unchanged)",
            "p_ok.gpio0.gpio_width = 8 (class structural, default 8, unchanged)",
            "p_ok.gpio0.input_sync_stages = 2 (class behavioral, default 2, unchanged)"};
        CHECK(dump == want_dump);
        if (dump != want_dump)
            for (const auto& l : dump) std::fprintf(stderr, "  %s\n", l.c_str());
        const auto changed = p_sync.gpio0->config_lines();
        CHECK(changed.size() == 4 &&
              changed[3] == "p_sync.gpio0.input_sync_stages = 3 (class behavioral, default 2, "
                            "changed)");
    });
    add_case("T8 refusals: structural width, behavioral depth, cx, rtl, wrong rung", [&] {
        auto refused_once = [](const view_base& v, const char* needle) {
            CHECK_EQ(v.refusals().size(), 1u);
            if (v.refusals().size() == 1) {
                CHECK(v.refusals()[0].find(needle) != std::string::npos);
                CHECK(v.refusals()[0].find("refused") != std::string::npos);
            }
        };
        refused_once(*p_width.gpio0, "gpio_width = 16");
        refused_once(*p_sync.gpio0, "input_sync_stages = 3");
        refused_once(*p_cx.gpio0, "abstraction = cx");
        refused_once(*p_rtl.gpio0, "abstraction = rtl");
        refused_once(*p_ut_as_lt.gpio0, "abstraction = lt");
        refused_once(*p_late.gpio0, "gpio_width = 16");
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    add_case("T8 C5.5: parameters are locked at end of elaboration", [&] {
        // Writes through the public CCI surface after elaboration must not take effect, whatever
        // the report actions are (errors are set to SC_DO_NOTHING in this test).
        const auto errors_before = sc_report_handler::get_count(SC_ERROR);
        const char* names[] = {"p_ok.gpio0.gpio_width", "p_ok.gpio0.input_sync_stages",
                               "p_ok.gpio0.abstraction", "p_ok.gpio0.trace_tx",
                               "p_ut_ok.gpio0.abstraction"};
        const cci::cci_value values[] = {cci::cci_value(16u), cci::cci_value(3u),
                                         cci::cci_value(std::string("cx")), cci::cci_value(true),
                                         cci::cci_value(std::string("lt"))};
        for (std::size_t i = 0; i < 5; ++i) {
            auto h = broker.get_param_handle(names[i]);
            CHECK(h.is_valid());
            if (!h.is_valid()) continue;
            CHECK(h.is_locked());
            CHECK(!h.unlock()); // locked by its owner; a handle cannot unlock it
            try {
                h.set_cci_value(values[i]);
            } catch (const sc_report&) {
            }
            CHECK(h.is_locked());
        }
        CHECK_EQ(sc_report_handler::get_count(SC_ERROR) - errors_before, 5);
        CHECK_EQ(p_ok.gpio0->gpio_params.gpio_width.get_value(), 8u);
        CHECK_EQ(p_ok.gpio0->gpio_params.input_sync_stages.get_value(), 2u);
        CHECK_EQ(p_ok.gpio0->abstraction.get_value(), std::string("lt"));
        CHECK_EQ(p_ok.gpio0->trace_tx.get_value(), false);
        CHECK_EQ(p_ut_ok.gpio0->abstraction.get_value(), std::string("ut"));
        CHECK(p_ok.gpio0->refusals().empty());
        for (const auto& l : p_ok.gpio0->config_lines())
            CHECK(l.find("unchanged") != std::string::npos);
        CHECK_EQ(p_ok.gpio0->functional_core().pin_mask(), 0xFFu);
    });
    return run_all(argc > 1 ? argv[1] : "");
}
