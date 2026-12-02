// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views_test.cpp
// Created     : 2026-11-27
// Description : I2C master UT and LT view tests.
// =============================================================================
// I2C master UT and LT views over TLM with transaction-level devices: commands reach every device
// on the bus at their edge time; the wired-AND bus combines the devices' answers, per bit for a
// stretch; a command lasts its I2CM-07 clocks at LT and completes within its store at UT; a reply
// recorded mid-advance by a decoupled initiator is the one the command samples; UT and LT give the
// same function, including the WRITE and READ after a NACK; the parameters refuse unsupported
// values. Expected values are typed by hand from Spec v1.2 (section 9 I2C master table, I2CM-01
// to I2CM-07, section 3), I2CM-03 and I2CM-07 as the reference RTL's description states them
// (kit v1.2.2, rtl_ref/p3_i2cm/spec.md), and Kalam IP contract 3 (C5, C8, C9, E6, R2).
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/i2cm/i2cm_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <deque>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace M = kalam::ip::i2cm;
namespace D = kalam::regs::generated;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false};
constexpr std::uint32_t CTRL = 0x00, PRESC = 0x04, CMD = 0x08, TXDATA = 0x0C, RXDATA = 0x10,
                        STATUS = 0x14;
constexpr std::uint32_t EN = 1u << 0;
constexpr std::uint32_t START = 1u << 0, STOP = 1u << 1, WRITE = 1u << 2, READ = 1u << 3,
                        NACK = 1u << 4;
constexpr std::uint32_t BUSY = 1u << 0, ACK_ERR = 1u << 1, BUS_ACTIVE = 1u << 2;

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }
// A decoupled CPU at kernel time edge 1 reaches cycle c with this local offset.
sc_time in_cycle(std::uint64_t c) { return T * (static_cast<double>(c) - 0.5); }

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

bool fired(const view_base& v, const std::string& id) {
    for (const auto& d : v.deviations())
        if (d == id) return true;
    return false;
}

// A device that records every bus event with the time it takes effect, and answers as configured.
struct probe final : sc_module, M::i2c_device_if {
    sc_export<M::i2c_device_if> i2c{"i2c"};
    enum class ev { start, stop, write, read };
    struct seen { sc_time at; ev what; std::uint8_t byte; bool nack; M::bus_timing timing; };
    std::vector<seen> events;
    bool ack = true;                 // the ACK every write gets, unless `ack_even` is set
    bool ack_even = false;           // acknowledge only even bytes
    M::bit_stretch write_stretch{}, read_stretch{};
    std::deque<std::uint8_t> reads;  // answers in order; 0xFF once empty
    std::uint8_t next_read = 0;      // with `count_reads`: answers 0, 1, 2 ...
    bool count_reads = false;
    explicit probe(sc_module_name n) : sc_module(n) { i2c.bind(*this); }
    void start(const sc_time& d, const M::bus_timing& t) override {
        events.push_back({sc_time_stamp() + d, ev::start, 0, false, t});
    }
    void stop(const sc_time& d, const M::bus_timing& t) override {
        events.push_back({sc_time_stamp() + d, ev::stop, 0, false, t});
    }
    M::write_reply write(std::uint8_t b, const sc_time& d, const M::bus_timing& t) override {
        events.push_back({sc_time_stamp() + d, ev::write, b, false, t});
        M::write_reply r;
        r.ack = ack_even ? (b & 1u) == 0 : ack;
        r.stretch = write_stretch;
        return r;
    }
    M::read_reply read(bool nack, const sc_time& d, const M::bus_timing& t) override {
        events.push_back({sc_time_stamp() + d, ev::read, 0, nack, t});
        M::read_reply r;
        r.stretch = read_stretch;
        if (count_reads) r.data = next_read++;
        else if (!reads.empty()) {
            r.data = reads.front();
            reads.pop_front();
        }
        return r;
    }
};

using evs = std::vector<std::pair<sc_time, probe::ev>>;
evs kinds(const probe& p) {
    evs v;
    for (const auto& e : p.events) v.emplace_back(e.at, e.what);
    return v;
}

// ---- LT: timing and the wired-AND bus, with the CPU at kernel time. -------------------------

struct timing_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"}, dev1{"dev1"};
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    std::uint32_t status15 = 99, status16 = 99, status134 = 99, status135 = 99, rx248 = 99,
                  rx249 = 99, status262 = 99, status263 = 99;
    explicit timing_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        i2cm->bus(dev1.i2c);
        cpu.socket.bind(i2cm->socket);
        dev0.ack = true;
        dev1.ack = false;
        // A WRITE: bit 0 is stretched 1 clock by dev1; the ACK bit 3 clocks by dev0 (25 ns rounded
        // up), which is longer than dev1's 2. Per bit, plus 2: (1 + 2) + (3 + 2) = 8 clocks.
        dev0.write_stretch[M::ack_bit] = sc_time(25, SC_NS);
        dev1.write_stretch[M::ack_bit] = sc_time(15, SC_NS);
        dev1.write_stretch[0] = sc_time(10, SC_NS);
        dev0.reads = {0xF5};
        dev1.reads = {0x3F};                      // wired-AND: 0x35
        dev1.read_stretch[3] = sc_time(15, SC_NS); // 2 + 2 clocks; dev0 does not stretch a read
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, 2); // cycle 1: T = 12 clocks, no synchroniser wait
        wait(T);
        cpu.write(CTRL, EN); // cycle 2
        wait(T);
        cpu.write(CMD, START); // cycle 3: edge 4, ends at 16
        wait_until(at_edge(15));
        status15 = cpu.read(STATUS);
        wait(T);
        status16 = cpu.read(STATUS);
        wait(T);
        cpu.write(TXDATA, 0xA0); // cycle 17
        wait(T);
        cpu.write(CMD, WRITE); // cycle 18: edge 19, 108 + 8 clocks, ends at 135
        wait_until(at_edge(134));
        status134 = cpu.read(STATUS);
        wait(T);
        status135 = cpu.read(STATUS);
        wait(T);
        cpu.write(CMD, READ | NACK); // cycle 136: edge 137, 108 + 4 clocks, ends at 249
        wait_until(at_edge(248));
        rx248 = cpu.read(RXDATA);
        wait(T);
        rx249 = cpu.read(RXDATA);
        wait(T);
        cpu.write(CMD, STOP); // cycle 250: edge 251, ends at 263
        wait_until(at_edge(262));
        status262 = cpu.read(STATUS);
        wait(T);
        status263 = cpu.read(STATUS);
    }
};

// ---- LT: a decoupled CPU runs ahead; the devices answer at the start edge's time, recorded while
// the engine advances, and the command samples that answer. ----------------------------------

struct ahead_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"};
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    std::uint32_t status128 = 99, status129 = 99, rx = 99;
    explicit ahead_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        cpu.socket.bind(i2cm->socket);
        dev0.write_stretch[M::ack_bit] = sc_time(10, SC_NS); // 1 clock, + 2
        dev0.reads = {0xC4};
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, 2, in_cycle(1));
        cpu.write(CTRL, EN, in_cycle(2));
        cpu.write(CMD, START, in_cycle(3));   // edge 4, ends at 16
        cpu.write(TXDATA, 0x5A, in_cycle(16));
        cpu.write(CMD, WRITE, in_cycle(17));  // edge 18, 108 + 3 clocks, ends at 129
        status128 = cpu.read(STATUS, in_cycle(128));
        status129 = cpu.read(STATUS, in_cycle(129));
        cpu.write(CMD, READ, in_cycle(130));  // edge 131, ends at 239
        rx = cpu.read(RXDATA, in_cycle(239)); // kernel time still edge 1
    }
};

// ---- LT: nobody on the bus, with PRESC = 0: every bit waits 2 clocks for the synchroniser. ---

struct empty_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    std::uint32_t rx57 = 99, rx = 99, status111 = 99, status112 = 99, status = 99,
                  status121 = 99, status122 = 99;
    explicit empty_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        cpu.socket.bind(i2cm->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, 0, in_cycle(1));
        cpu.write(CTRL, EN, in_cycle(2));
        cpu.write(CMD, READ, in_cycle(3));     // edge 4, 9 x (4 + 2) clocks, ends at 58
        rx57 = cpu.read(RXDATA, in_cycle(57));
        rx = cpu.read(RXDATA, in_cycle(58));   // released SDA: 0xFF
        cpu.write(CMD, WRITE, in_cycle(59));   // edge 60, ends at 114, not acknowledged
        status111 = cpu.read(STATUS, in_cycle(111));
        status112 = cpu.read(STATUS, in_cycle(112)); // the ACK is sampled 2 clocks before the end
        status = cpu.read(STATUS, in_cycle(114));
        cpu.write(CMD, START, in_cycle(115));  // edge 116, 4 + 2 clocks, ends at 122
        status121 = cpu.read(STATUS, in_cycle(121));
        status122 = cpu.read(STATUS, in_cycle(122));
    }
};

// ---- LT: a WRITE and a READ after a NACK run; a READ keeps ACK_ERR, an acknowledged WRITE clears
// it. -----------------------------------------------------------------------------------------

struct after_nack_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"};
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    std::uint32_t status113 = 99, status116 = 99, status223 = 99, rx224 = 99, status328 = 99,
                  status329 = 99, status335 = 99;
    initiator::result read_cmd{}, write_cmd{};
    explicit after_nack_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        cpu.socket.bind(i2cm->socket);
        dev0.ack_even = true;
        dev0.reads = {0x3C};
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, 2, in_cycle(1)); // T = 12 clocks, a quarter is 3
        cpu.write(CTRL, EN, in_cycle(2));
        cpu.write(TXDATA, 0x01, in_cycle(3));
        cpu.write(CMD, WRITE, in_cycle(4)); // edge 5, ends at 113: odd byte, NACK
        status113 = cpu.read(STATUS, in_cycle(113));
        read_cmd = cpu.access(tlm::TLM_WRITE_COMMAND, CMD, READ, in_cycle(114)); // edge 115
        status116 = cpu.read(STATUS, in_cycle(116));
        status223 = cpu.read(STATUS, in_cycle(223)); // the READ ends at 223
        rx224 = cpu.read(RXDATA, in_cycle(224));
        cpu.write(TXDATA, 0x02, in_cycle(225));
        write_cmd = cpu.access(tlm::TLM_WRITE_COMMAND, CMD, WRITE, in_cycle(226)); // edge 227
        status328 = cpu.read(STATUS, in_cycle(328));
        status329 = cpu.read(STATUS, in_cycle(329)); // the ACK loads 0, 6 clocks before the end
        status335 = cpu.read(STATUS, in_cycle(335));
    }
};

// ---- LT: a stretch longer than the reply input holds is shortened and reported. -------------

struct saturate_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"};
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    std::uint32_t status10 = 99;
    saturate_lt(sc_module_name n, const sc_time& stretch) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        cpu.socket.bind(i2cm->socket);
        dev0.write_stretch[M::ack_bit] = stretch;
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, 0, in_cycle(1));
        cpu.write(CTRL, EN, in_cycle(2));
        cpu.write(CMD, WRITE, in_cycle(3));        // edge 4
        status10 = cpu.read(STATUS, in_cycle(10)); // edge 5 sampled the stretch
    }
};

// The most clocks of stretching the reply input holds; one stretched bit adds its stretch and 2.
constexpr std::uint64_t max_stretch = M::reply::max_stretch;
sc_time ticks(std::uint64_t v) { return sc_time::from_value(v); }

// ---- UT: a command completes within its store. ----------------------------------------------

struct run_ut final : sc_module {
    sticky_fault_sink faults;
    probe dev0{"dev0"};
    std::unique_ptr<M::ut> i2cm, idle; // `idle` is never accessed
    initiator cpu{"cpu"};
    std::uint32_t ignored = 99, started = 99, nacked = 99, after_read = 99, rx1 = 99, acked = 99,
                  renacked = 99, stopped = 99, restarted = 99, rx2 = 99, ended = 99;
    explicit run_ut(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::ut>("i2cm0", D::soc_i2cm0, manifest_identity(), faults);
        idle = std::make_unique<M::ut>("idle", D::soc_i2cm0, manifest_identity(), faults);
        i2cm->bus(dev0.i2c);
        cpu.socket.bind(i2cm->socket);
        dev0.ack = false;
        dev0.write_stretch[M::ack_bit] = sc_time(50, SC_NS); // UT has no clock: not passed on
        dev0.reads = {0x6B, 0x2C};
        SC_THREAD(script);
    }
    void script() {
        i2cm->reset();
        cpu.write(CMD, START); // I2CM-05: EN = 0, ignored
        ignored = cpu.read(STATUS);
        cpu.write(CTRL, EN);
        cpu.write(CMD, START);
        started = cpu.read(STATUS);
        cpu.write(TXDATA, 0x90);
        cpu.write(CMD, WRITE);
        nacked = cpu.read(STATUS);
        cpu.write(CMD, READ); // runs after the NACK
        after_read = cpu.read(STATUS);
        rx1 = cpu.read(RXDATA);
        dev0.ack = true;
        cpu.write(CMD, WRITE); // runs, acknowledged
        acked = cpu.read(STATUS);
        dev0.ack = false;
        cpu.write(CMD, WRITE);
        renacked = cpu.read(STATUS);
        cpu.write(CMD, STOP);
        stopped = cpu.read(STATUS);
        cpu.write(CMD, START);
        restarted = cpu.read(STATUS);
        cpu.write(CMD, READ | NACK);
        rx2 = cpu.read(RXDATA);
        cpu.write(CMD, STOP);
        ended = cpu.read(STATUS);
    }
};

// ---- Cross-rung equivalence: one script at UT and at LT. ------------------------------------

struct script_result {
    std::vector<std::uint32_t> status, rx;
    std::vector<int> responses;
};

// For each byte: START, WRITE it, READ (NACK on every other one), WRITE it with bit 0 flipped,
// STOP. The device acknowledges even bytes only, so every byte pair has one NACK: the READ after an
// odd byte runs with ACK_ERR = 1 and keeps it, and the even WRITE after it loads 0.
void equivalence_script(initiator& cpu, script_result& out, bool poll) {
    const std::uint8_t bytes[] = {0x00, 0x01, 0x5A, 0x83, 0xC4, 0xFF};
    auto finish = [&] {
        if (!poll) return;
        wait(T);
        while (cpu.read(STATUS) & BUSY) wait(T);
        wait(T);
    };
    auto cmd = [&](std::uint32_t v) {
        const auto r = cpu.access(tlm::TLM_WRITE_COMMAND, CMD, v, SC_ZERO_TIME);
        out.responses.push_back(int(r.response));
        finish();
        out.status.push_back(cpu.read(STATUS));
        if (poll) wait(T);
    };
    if (poll) {
        cpu.write(PRESC, 0);
        wait(T);
    }
    cpu.write(CTRL, EN);
    if (poll) wait(T);
    for (unsigned i = 0; i < 6; ++i) {
        cmd(START);
        cpu.write(TXDATA, bytes[i]);
        if (poll) wait(T);
        cmd(WRITE);
        cmd(i % 2 ? READ | NACK : READ);
        out.rx.push_back(cpu.read(RXDATA));
        if (poll) wait(T);
        cpu.write(TXDATA, bytes[i] ^ 1u);
        if (poll) wait(T);
        cmd(WRITE);
        cmd(STOP);
    }
}

struct equiv final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe lt_dev{"lt_dev"}, ut_dev{"ut_dev"};
    std::unique_ptr<M::lt> lt_i2cm;
    std::unique_ptr<M::ut> ut_i2cm;
    initiator lt_cpu{"lt_cpu"}, ut_cpu{"ut_cpu"};
    script_result lt_out, ut_out;
    explicit equiv(sc_module_name n) : sc_module(n) {
        lt_i2cm = std::make_unique<M::lt>("lt_i2cm", D::soc_i2cm0, manifest_identity(), frame,
                                          faults, T);
        ut_i2cm = std::make_unique<M::ut>("ut_i2cm", D::soc_i2cm0, manifest_identity(), faults);
        lt_i2cm->bus(lt_dev.i2c);
        ut_i2cm->bus(ut_dev.i2c);
        lt_dev.ack_even = ut_dev.ack_even = true;
        lt_dev.count_reads = ut_dev.count_reads = true;
        lt_cpu.socket.bind(lt_i2cm->socket);
        ut_cpu.socket.bind(ut_i2cm->socket);
        SC_THREAD(lt_script);
        SC_THREAD(ut_script);
    }
    void lt_script() {
        wait_until(at_edge(1));
        equivalence_script(lt_cpu, lt_out, true);
    }
    void ut_script() {
        ut_i2cm->reset();
        equivalence_script(ut_cpu, ut_out, false);
    }
};

// ---- Parameters: unsupported values are refused at end of elaboration. ---------------------

struct params_bench final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> i2cm;
    std::unique_ptr<M::ut> i2cm_ut;
    explicit params_bench(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm_ut = std::make_unique<M::ut>("i2cm1", D::soc_i2cm0, manifest_identity(), faults);
    }
};

bool only_refusal(const view_base& v, const char* param) {
    return v.refusals().size() == 1 && v.refusals().front().find(param) != std::string::npos;
}

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
    broker.set_preset_cci_value("bad.i2cm0.presc_reset", cci::cci_value(61u));
    broker.set_preset_cci_value("bad.i2cm1.clock_stretch", cci::cci_value(false));

    timing_lt timing("timing");
    ahead_lt ahead("ahead");
    empty_lt empty("empty");
    after_nack_lt after_nack("after_nack");
    // Saturation boundaries: the largest sc_time, one tick less, the 1 s control, exactly the
    // largest stretch the input holds with the synchroniser's 2 clocks, and one tick more.
    const sc_time period_ticks = T;
    saturate_lt sat_max("sat_max", sc_max_time());
    saturate_lt sat_max_less("sat_max_less", ticks(sc_max_time().value() - 1));
    saturate_lt sat("sat", sc_time(1, SC_SEC)); // 10^8 clocks
    saturate_lt sat_edge("sat_edge", ticks((max_stretch - 2) * period_ticks.value()));
    saturate_lt sat_over("sat_over", ticks((max_stretch - 2) * period_ticks.value() + 1));
    run_ut ut("ut");
    equiv eq("eq");
    params_bench bad("bad");
    sc_start(at_edge(4000));

    using E = probe::ev;
    add_case("I2CM-01, I2CM-02, I2CM-04, I2CM-07, E6, R2: every command reaches every device at its "
             "edge; BUSY lasts the command's periods of 4 x (PRESC + 1) clocks plus, for each bit "
             "a slave stretches, the longest stretch and 2 clocks; the lines are wired-AND (LT)", [&] {
        const evs want{{at_edge(4), E::start}, {at_edge(19), E::write}, {at_edge(137), E::read},
                       {at_edge(251), E::stop}};
        CHECK(kinds(timing.dev0) == want);
        CHECK(kinds(timing.dev1) == want);
        if (timing.dev0.events.size() == 4) {
            CHECK_EQ(timing.dev0.events[1].byte, std::uint8_t(0xA0));
            CHECK(timing.dev0.events[2].nack);
        }
        CHECK_EQ(timing.status15, BUSY | BUS_ACTIVE); // BUS_ACTIVE rises with BUSY
        CHECK_EQ(timing.status16, BUS_ACTIVE);
        CHECK_EQ(timing.status134, BUSY | BUS_ACTIVE);
        CHECK_EQ(timing.status135, BUS_ACTIVE); // dev0 acknowledged, dev1 did not: ACK
        CHECK_EQ(timing.rx248, 0u);
        CHECK_EQ(timing.rx249, 0x35u); // 0xF5 AND 0x3F
        CHECK_EQ(timing.status262, BUSY | BUS_ACTIVE);
        CHECK_EQ(timing.status263, 0u);
        CHECK(timing.faults.empty());
        const auto st = stats_of(*timing.i2cm);
        CHECK(has(st, "\"ip\":\"i2c_master\""));
        CHECK(has(st, "\"rung\":\"lt\""));
        CHECK(has(st, "\"starts\":1,\"stops\":1,\"byte_writes\":1,\"byte_reads\":1,\"completed\":4,"
                      "\"nacked_writes\":0,\"busy_cycles\":252,\"stretch_cycles\":12,"));
        CHECK(has(st, "\"saturated_stretches\":0}"));
        CHECK(fired(*timing.i2cm, "LT-I2C-BYTE-REPLY"));
        CHECK(has(st, "\"deviations\":[\"LT-I2C-BYTE-REPLY\"]"));
    });
    add_case("I2CM-02, I2CM-04, E6: a decoupled CPU's commands reach the device at their edges; the "
             "stretch and byte recorded while its accesses advance the engine are the ones the "
             "command uses (LT)", [&] {
        CHECK(kinds(ahead.dev0) ==
              (evs{{at_edge(4), E::start}, {at_edge(18), E::write}, {at_edge(131), E::read}}));
        CHECK_EQ(ahead.status128, BUSY | BUS_ACTIVE);
        CHECK_EQ(ahead.status129, BUS_ACTIVE);
        CHECK_EQ(ahead.rx, 0xC4u);
        CHECK(ahead.faults.empty());
        CHECK(has(stats_of(*ahead.i2cm), "\"lt_input_skew\":0,"));
    });
    add_case("I2CM-01, I2CM-03, I2CM-07: with no device on the bus a READ receives 0xFF and a WRITE "
             "is not acknowledged; with PRESC = 0 every bit of every command waits 2 clocks for "
             "the synchroniser (LT)", [&] {
        CHECK_EQ(empty.rx57, 0u);
        CHECK_EQ(empty.rx, 0xFFu);
        CHECK_EQ(empty.status111, BUSY);
        CHECK_EQ(empty.status112, BUSY | ACK_ERR); // 2 x (PRESC + 1) clocks early
        CHECK_EQ(empty.status, ACK_ERR);
        CHECK_EQ(empty.status121, BUSY | BUS_ACTIVE); // START cleared ACK_ERR as BUSY rose
        CHECK_EQ(empty.status122, BUS_ACTIVE);
        CHECK(empty.faults.empty());
        CHECK(has(stats_of(*empty.i2cm), "\"busy_cycles\":114,\"stretch_cycles\":0,"));
    });
    add_case("I2CM-03, I2CM-05: after a NACK a READ and a WRITE run; the READ keeps ACK_ERR, the "
             "acknowledged WRITE loads 0 on the edge that starts quarter 2 of its ACK bit (LT)", [&] {
        CHECK_EQ(after_nack.status113, ACK_ERR);
        CHECK(after_nack.read_cmd.response == tlm::TLM_OK_RESPONSE);
        CHECK_EQ(after_nack.status116, BUSY | ACK_ERR);
        CHECK_EQ(after_nack.status223, ACK_ERR);
        CHECK_EQ(after_nack.rx224, 0x3Cu);
        CHECK(after_nack.write_cmd.response == tlm::TLM_OK_RESPONSE);
        CHECK_EQ(after_nack.status328, BUSY | ACK_ERR);
        CHECK_EQ(after_nack.status329, BUSY);
        CHECK_EQ(after_nack.status335, 0u);
        CHECK(kinds(after_nack.dev0) == (evs{{at_edge(5), E::write}, {at_edge(115), E::read},
                                            {at_edge(227), E::write}}));
        CHECK(after_nack.faults.empty());
        const auto st = stats_of(*after_nack.i2cm);
        CHECK(has(st, "\"blocked_accesses\":0,"));
        CHECK(has(st, "\"completed\":3,\"nacked_writes\":1,"));
    });
    add_case("I2CM-02, I2CM-07: a stretch whose clocks, with the synchroniser's 2, exceed what the "
             "reply input holds is shortened and reported, not silently wrapped, up to "
             "sc_max_time(); one that fits is kept whole (LT)", [&] {
        for (const saturate_lt* b : {&sat_max, &sat_max_less, &sat, &sat_over}) {
            const auto st = stats_of(*b->i2cm);
            CHECK(has(st, "\"saturated_stretches\":1}"));
            CHECK(has(st, "\"stretch_cycles\":8388607,"));
            CHECK_EQ(b->status10, BUSY);
            CHECK(b->i2cm->saturated_stretches() == 1);
        }
        const auto edge = stats_of(*sat_edge.i2cm);
        CHECK(has(edge, "\"saturated_stretches\":0}"));
        CHECK(has(edge, "\"stretch_cycles\":8388607,"));
        CHECK_EQ(sat_edge.status10, BUSY);
        CHECK_EQ(sc_report_handler::get_count("kalam/ip/i2c_master/stretch-saturated"), 4);
    });
    add_case("I2CM-03, I2CM-07 as the reference RTL describes them: no report of either rung "
             "carries a provisional or synchroniser-latency label; every report carries the "
             "ordinary spec-default configuration, and one no access has reached no deviation",
             [&] {
        for (const view_base* v : {static_cast<const view_base*>(timing.i2cm.get()),
                                   static_cast<const view_base*>(empty.i2cm.get()),
                                   static_cast<const view_base*>(after_nack.i2cm.get()),
                                   static_cast<const view_base*>(ut.i2cm.get()),
                                   static_cast<const view_base*>(ut.idle.get()),
                                   static_cast<const view_base*>(eq.lt_i2cm.get()),
                                   static_cast<const view_base*>(eq.ut_i2cm.get())}) {
            CHECK(!fired(*v, "PROVISIONAL-I2C-STATUS-PHASE"));
            CHECK(!fired(*v, "LT-I2C-NO-SYNC-LATENCY"));
            CHECK(has(stats_of(*v), "\"config\":\"spec-default\","));
        }
        CHECK(has(stats_of(*ut.idle), "\"deviations\":[]"));
        CHECK(has(stats_of(*empty.i2cm), "\"deviations\":[\"LT-I2C-BYTE-REPLY\"]"));
    });
    add_case("I2CM-03, I2CM-05, UT-COMMAND-INSTANT, C3, C9: at UT a command completes within its "
             "store, BUSY is never observed, a READ and a WRITE after a NACK run as at LT, and the "
             "cycle statistics read n/a (UT)", [&] {
        CHECK_EQ(ut.ignored, 0u);
        CHECK_EQ(ut.started, BUS_ACTIVE);
        CHECK_EQ(ut.nacked, ACK_ERR | BUS_ACTIVE);
        CHECK_EQ(ut.after_read, ACK_ERR | BUS_ACTIVE); // a READ keeps ACK_ERR
        CHECK_EQ(ut.rx1, 0x6Bu);
        CHECK_EQ(ut.acked, BUS_ACTIVE); // an acknowledged WRITE loads 0
        CHECK_EQ(ut.renacked, ACK_ERR | BUS_ACTIVE);
        CHECK_EQ(ut.stopped, ACK_ERR);
        CHECK_EQ(ut.restarted, BUS_ACTIVE);
        CHECK_EQ(ut.rx2, 0x2Cu);
        CHECK_EQ(ut.ended, 0u);
        CHECK(kinds(ut.dev0) == (evs{{SC_ZERO_TIME, E::start}, {SC_ZERO_TIME, E::write},
                                     {SC_ZERO_TIME, E::read}, {SC_ZERO_TIME, E::write},
                                     {SC_ZERO_TIME, E::write}, {SC_ZERO_TIME, E::stop},
                                     {SC_ZERO_TIME, E::start}, {SC_ZERO_TIME, E::read},
                                     {SC_ZERO_TIME, E::stop}}));
        CHECK(fired(*ut.i2cm, "UT-COMMAND-INSTANT"));
        CHECK(ut.faults.empty());
        const auto st = stats_of(*ut.i2cm);
        CHECK(has(st, "\"rung\":\"ut\""));
        CHECK(has(st, "\"blocked_accesses\":0,"));
        // C3, C9: no time passes at UT, so the cycle counts are not available there, before or
        // after a command; event counts are.
        CHECK(has(st, "\"completed\":9,\"nacked_writes\":2,\"busy_cycles\":\"n/a (UT)\","
                      "\"stretch_cycles\":\"n/a (UT)\",\"cmd_ignored_disabled\":1,"));
        CHECK(has(stats_of(*ut.idle), "\"completed\":0,\"nacked_writes\":0,"
                                      "\"busy_cycles\":\"n/a (UT)\",\"stretch_cycles\":\"n/a (UT)\","));
    });
    add_case("Contract 3 cross-rung equivalence: the same script gives the same status, bytes, "
             "responses and bus events at UT and LT, including the READ and WRITE after a NACK",
             [&] {
        // Per byte: START, WRITE, READ, WRITE, STOP. An even byte: its WRITE is acknowledged and
        // the flipped one is not. An odd byte: NACK, the READ keeps ACK_ERR, the even WRITE loads 0.
        const std::vector<std::uint32_t> even{BUS_ACTIVE, BUS_ACTIVE, BUS_ACTIVE,
                                              ACK_ERR | BUS_ACTIVE, ACK_ERR};
        const std::vector<std::uint32_t> odd{BUS_ACTIVE, ACK_ERR | BUS_ACTIVE,
                                             ACK_ERR | BUS_ACTIVE, BUS_ACTIVE, 0};
        std::vector<std::uint32_t> want;
        for (int i = 0; i < 6; ++i) want.insert(want.end(), (i % 2 ? odd : even).begin(),
                                                (i % 2 ? odd : even).end());
        CHECK(eq.lt_out.status == want);
        CHECK(eq.ut_out.status == want);
        CHECK(eq.lt_out.rx == eq.ut_out.rx);
        CHECK(eq.lt_out.responses == eq.ut_out.responses);
        CHECK_EQ(eq.lt_out.responses.size(), 30u);
        for (int r : eq.lt_out.responses) CHECK_EQ(r, int(tlm::TLM_OK_RESPONSE));
        CHECK_EQ(eq.lt_dev.events.size(), 30u);
        CHECK_EQ(eq.lt_dev.events.size(), eq.ut_dev.events.size());
        for (std::size_t i = 0; i < eq.lt_dev.events.size() && i < eq.ut_dev.events.size(); ++i) {
            const auto &a = eq.lt_dev.events[i], &b = eq.ut_dev.events[i];
            CHECK(a.what == b.what && a.byte == b.byte && a.nack == b.nack);
        }
        // Every READ ran: the device answered 0 to 5.
        CHECK(eq.lt_out.rx == (std::vector<std::uint32_t>{0, 1, 2, 3, 4, 5}));
        CHECK(eq.faults.empty());
    });
    add_case("I2CM-07: every device gets each command's bit timing: the master's clock, a quarter "
             "of PRESC + 1 clocks, quarter 1's wait of (2 - PRESC) clocks when PRESC < 2 and the "
             "2-flop synchroniser; UT gives a zero clock", [&] {
        auto all = [](const probe& p, const sc_time& clock, std::uint32_t quarter,
                      std::uint32_t wait) {
            bool ok = !p.events.empty();
            for (const auto& e : p.events)
                ok = ok && e.timing.clock == clock && e.timing.quarter == quarter &&
                     e.timing.q1_wait == wait && e.timing.sync == 2;
            return ok;
        };
        CHECK(all(timing.dev0, T, 3, 0)); // PRESC = 2
        CHECK(all(timing.dev1, T, 3, 0));
        CHECK(all(eq.lt_dev, T, 1, 2));   // PRESC = 0
        CHECK(all(eq.ut_dev, SC_ZERO_TIME, 63, 0)); // the reset value, 62
    });
    add_case("C5: unsupported presc_reset and clock_stretch are refused; defaults are not", [&] {
        CHECK(only_refusal(*bad.i2cm, "presc_reset"));
        CHECK(only_refusal(*bad.i2cm_ut, "clock_stretch"));
        for (const view_base* v : {static_cast<const view_base*>(timing.i2cm.get()),
                                   static_cast<const view_base*>(ut.i2cm.get()),
                                   static_cast<const view_base*>(eq.lt_i2cm.get())})
            CHECK(v->refusals().empty());
        CHECK_EQ(timing.i2cm->i2cm_params.presc_reset.get_value(), 62u);
        CHECK(timing.i2cm->i2cm_params.clock_stretch.get_value());
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
