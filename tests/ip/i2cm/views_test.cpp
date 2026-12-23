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
// values. Expected values are typed by hand from Spec v1.2.1 (section 9 I2C master table, I2CM-01
// to I2CM-08, section 3) and Kalam IP contract 3 (C5, C8, C9, E6, R2).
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
    enum class ev { start, stop, write, read, release };
    struct seen { sc_time at; ev what; std::uint8_t byte; bool nack; M::bus_timing timing; };
    std::vector<seen> events;
    bool ack = true;                 // the ACK every write gets, unless `ack_even` is set
    bool ack_even = false;           // acknowledge only even bytes
    M::bit_stretch write_stretch{}, read_stretch{};
    sc_time start_stretch, stop_stretch;
    std::deque<std::uint8_t> reads;  // answers in order; 0xFF once empty
    std::uint8_t next_read = 0;      // with `count_reads`: answers 0, 1, 2 ...
    bool count_reads = false;
    explicit probe(sc_module_name n) : sc_module(n) { i2c.bind(*this); }
    sc_time start(const sc_time& d, const M::bus_timing& t) override {
        events.push_back({sc_time_stamp() + d, ev::start, 0, false, t});
        return start_stretch;
    }
    sc_time stop(const sc_time& d, const M::bus_timing& t) override {
        events.push_back({sc_time_stamp() + d, ev::stop, 0, false, t});
        return stop_stretch;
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
    void release(const sc_time& d) override {
        events.push_back({sc_time_stamp() + d, ev::release, 0, false, {}});
    }
};

using evs = std::vector<std::pair<sc_time, probe::ev>>; // what a device saw, and when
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
    std::uint32_t status15 = 99, status16 = 99, status129 = 99, status130 = 99, rx240 = 99,
                  rx241 = 99, status254 = 99, status255 = 99;
    explicit timing_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        i2cm->bus(dev1.i2c);
        cpu.socket.bind(i2cm->socket);
        dev0.ack = true;
        dev1.ack = false;
        // PRESC = 2, so a quarter is 3 clocks. A WRITE: dev1 holds SCL low 1 clock in bit 0, so
        // quarter 2 starts on the third edge after it, 4 clocks after quarter 1: 1 more than 3. In
        // the ACK bit dev0 holds longest, 25 ns: the third edge after it is 5 clocks on, 2 more.
        dev0.write_stretch[M::ack_bit] = sc_time(25, SC_NS);
        dev1.write_stretch[M::ack_bit] = sc_time(15, SC_NS);
        dev1.write_stretch[0] = sc_time(10, SC_NS);
        dev0.reads = {0xF5};
        dev1.reads = {0x3F};                      // wired-AND: 0x35
        dev1.read_stretch[3] = sc_time(15, SC_NS); // 1 more; dev0 does not stretch a read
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
        cpu.write(CMD, WRITE); // cycle 18: edge 19, 108 + 3 clocks, ends at 130
        wait_until(at_edge(129));
        status129 = cpu.read(STATUS);
        wait(T);
        status130 = cpu.read(STATUS);
        wait(T);
        cpu.write(CMD, READ | NACK); // cycle 131: edge 132, 108 + 1 clocks, ends at 241
        wait_until(at_edge(240));
        rx240 = cpu.read(RXDATA);
        wait(T);
        rx241 = cpu.read(RXDATA);
        wait(T);
        cpu.write(CMD, STOP); // cycle 242: edge 243, ends at 255
        wait_until(at_edge(254));
        status254 = cpu.read(STATUS);
        wait(T);
        status255 = cpu.read(STATUS);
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
    std::uint32_t status126 = 99, status127 = 99, rx = 99;
    explicit ahead_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        cpu.socket.bind(i2cm->socket);
        dev0.write_stretch[M::ack_bit] = sc_time(10, SC_NS); // quarter 1 lasts 4 clocks, not 3
        dev0.reads = {0xC4};
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, 2, in_cycle(1));
        cpu.write(CTRL, EN, in_cycle(2));
        cpu.write(CMD, START, in_cycle(3));   // edge 4, ends at 16
        cpu.write(TXDATA, 0x5A, in_cycle(16));
        cpu.write(CMD, WRITE, in_cycle(17));  // edge 18, 108 + 1 clocks, ends at 127
        status126 = cpu.read(STATUS, in_cycle(126));
        status127 = cpu.read(STATUS, in_cycle(127));
        cpu.write(CMD, READ, in_cycle(128));  // edge 129, ends at 237
        rx = cpu.read(RXDATA, in_cycle(237)); // kernel time still edge 1
    }
};

// ---- LT: nobody on the bus, with PRESC = 0: each bit that releases SCL waits 2 clocks. --------

struct empty_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    std::uint32_t rx55 = 99, rx = 99, status109 = 99, status110 = 99, status = 99,
                  status119 = 99, status120 = 99;
    explicit empty_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        cpu.socket.bind(i2cm->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, 0, in_cycle(1));
        cpu.write(CTRL, EN, in_cycle(2));
        // Edge 4. SCL is high after reset, so bit 0 does not wait: 4 + 8 x (4 + 2), ends at 56.
        cpu.write(CMD, READ, in_cycle(3));
        rx55 = cpu.read(RXDATA, in_cycle(55));
        rx = cpu.read(RXDATA, in_cycle(56));   // released SDA: 0xFF
        cpu.write(CMD, WRITE, in_cycle(57));   // edge 58, 54 clocks, ends at 112, not acknowledged
        status109 = cpu.read(STATUS, in_cycle(109));
        status110 = cpu.read(STATUS, in_cycle(110)); // the ACK is sampled 2 clocks before the end
        status = cpu.read(STATUS, in_cycle(112));
        cpu.write(CMD, START, in_cycle(113));  // edge 114, 4 + 2 clocks, ends at 120
        status119 = cpu.read(STATUS, in_cycle(119));
        status120 = cpu.read(STATUS, in_cycle(120));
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

// The same on the shortest clock sc_time can hold, 1 tick, where a hold is the most clocks it can be.
struct fastest_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"};
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    std::uint32_t busy = 99;
    fastest_lt(sc_module_name n, const sc_time& hold) : sc_module(n) {
        const sc_time tick = sc_time::from_value(1);
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, tick);
        i2cm->bus(dev0.i2c);
        cpu.socket.bind(i2cm->socket);
        for (auto& s : dev0.write_stretch) s = hold;
        SC_THREAD(script);
    }
    void script() {
        const sc_time tick = sc_time::from_value(1);
        wait(tick);
        cpu.write(PRESC, 0);
        wait(tick);
        cpu.write(CTRL, EN);
        wait(tick);
        cpu.write(CMD, WRITE);
        wait(8 * tick);
        busy = cpu.read(STATUS);
    }
};

// The most clocks of stretching the reply input holds. With PRESC = 0 a hold of n clocks adds n.
constexpr std::uint64_t max_stretch = M::reply::max_stretch;
sc_time ticks(std::uint64_t v) { return sc_time::from_value(v); }

// ---- LT: one stretched bit of a WRITE, for the start of quarter 2 (I2CM-07). ----------------

struct stretched_lt final : sc_module {
    struct plan {
        std::uint32_t presc;
        unsigned bit;       // the stretched bit
        std::uint64_t hold; // how long it holds SCL low after the master releases it, in ps
        bool idle = false;  // no START first: the WRITE finds SCL high
    };
    const plan how;
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"};
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    std::uint64_t clocks = 0; // BUSY = 1, the WRITE alone
    stretched_lt(sc_module_name n, const plan& p) : sc_module(n), how(p) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        cpu.socket.bind(i2cm->socket);
        dev0.write_stretch[p.bit] = sc_time(double(p.hold), SC_PS);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, how.presc);
        wait(T);
        cpu.write(CTRL, EN);
        wait(T);
        if (!how.idle) {
            cpu.write(CMD, START);
            wait(T);
            while (cpu.read(STATUS) & BUSY) wait(T);
            wait(T);
        }
        cpu.write(CMD, WRITE);
        wait(T);
        for (; cpu.read(STATUS) & BUSY; wait(T)) ++clocks;
    }
};

// ---- LT: every command, at one PRESC, with one hold of SCL in each (I2CM-07). ---------------
// The hold is in the one bit of a START or STOP and in the ACK bit of a WRITE or READ. Nobody
// acknowledges the WRITE, so the edge that loads ACK_ERR shows.

struct matrix_lt final : sc_module {
    const std::uint32_t presc;
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"};
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    // BUSY = 1, in clocks: START after reset, WRITE, READ, repeated START, STOP, START after the STOP.
    std::vector<std::uint64_t> clocks;
    std::uint64_t ack_lead = 0; // of those of the WRITE, the last ones with ACK_ERR = 1
    matrix_lt(sc_module_name n, std::uint32_t p, std::uint64_t hold_ps) : sc_module(n), presc(p) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        cpu.socket.bind(i2cm->socket);
        const sc_time hold(double(hold_ps), SC_PS);
        dev0.ack = false;
        dev0.start_stretch = dev0.stop_stretch = hold;
        dev0.write_stretch[M::ack_bit] = dev0.read_stretch[M::ack_bit] = hold;
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        cpu.write(PRESC, presc);
        wait(T);
        cpu.write(CTRL, EN);
        for (std::uint32_t cmd : {START, WRITE, READ, START, STOP, START}) {
            wait(T);
            cpu.write(CMD, cmd);
            wait(T);
            std::uint64_t n = 0;
            for (std::uint32_t s; (s = cpu.read(STATUS)) & BUSY; wait(T)) {
                ++n;
                if (cmd == WRITE && (s & ACK_ERR)) ++ack_lead;
            }
            clocks.push_back(n);
        }
    }
};

// ---- UT: a command completes within its store. ----------------------------------------------

// A reset of the master in a WRITE, then one between commands, then one on an idle bus, then one that
// a decoupled CPU's access passes before simulated time reaches it.
struct reset_lt final : sc_module {
    scripted_control frame{
        make_frame({{1, RUN}, {40, RST}, {42, RUN}, {80, RST}, {83, RUN}, {120, RST}, {122, RUN},
                    {160, RST}, {162, RUN}})};
    sticky_fault_sink faults;
    probe dev0{"dev0"}, dev1{"dev1"};
    std::unique_ptr<M::lt> i2cm;
    initiator cpu{"cpu"};
    explicit reset_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cm->bus(dev0.i2c);
        i2cm->bus(dev1.i2c);
        cpu.socket.bind(i2cm->socket);
        SC_THREAD(script);
    }
    void command(std::uint64_t cycle, std::uint32_t v) {
        wait_until(at_edge(cycle));
        cpu.write(CMD, v);
    }
    void setup(std::uint64_t cycle) {
        wait_until(at_edge(cycle));
        cpu.write(PRESC, 2);
        wait_until(at_edge(cycle + 1));
        cpu.write(CTRL, EN);
    }
    void script() {
        setup(1);
        command(3, START);  // edges 4 to 16
        command(17, WRITE); // from edge 18; the reset at 41 cuts it short
        setup(43);
        command(45, START); // edges 46 to 58; then SCL stays low until the reset at 81
        setup(84);
        command(86, START); // edges 87 to 99
        command(99, STOP);  // edges 100 to 112
        setup(123);
        command(125, START); // edges 126 to 138
        wait_until(at_edge(150));
        cpu.read(STATUS, in_cycle(165)); // applies the reset at 161
    }
};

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

struct reset_ut final : sc_module {
    sticky_fault_sink faults;
    probe dev0{"dev0"}, dev1{"dev1"};
    std::unique_ptr<M::ut> i2cm;
    initiator cpu{"cpu"};
    explicit reset_ut(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::ut>("i2cm0", D::soc_i2cm0, manifest_identity(), faults);
        i2cm->bus(dev0.i2c);
        i2cm->bus(dev1.i2c);
        cpu.socket.bind(i2cm->socket);
        SC_THREAD(script);
    }
    void script() {
        i2cm->reset(); // an idle bus
        cpu.write(CTRL, EN);
        cpu.write(CMD, START);
        i2cm->reset(); // SCL held low
        cpu.write(CTRL, EN);
        cpu.write(CMD, START);
        cpu.write(CMD, STOP);
        i2cm->reset(); // an idle bus again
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
    // Saturation boundaries: the largest sc_time, one tick less, the 1 s control, one tick less than
    // the first hold that adds too much, and that hold.
    const sc_time period_ticks = T;
    saturate_lt sat_max("sat_max", sc_max_time());
    saturate_lt sat_max_less("sat_max_less", ticks(sc_max_time().value() - 1));
    saturate_lt sat("sat", sc_time(1, SC_SEC)); // 10^8 clocks
    saturate_lt sat_edge("sat_edge", ticks((max_stretch + 1) * period_ticks.value() - 1));
    saturate_lt sat_over("sat_over", ticks((max_stretch + 1) * period_ticks.value()));
    // Quarter 2 starts on the later of PRESC + 1 clocks after quarter 1 starts and the third rising
    // edge after SCL is high. The clocks a WRITE then takes, typed by hand: 36 (PRESC + 1), and at
    // PRESC = 0 the 2-clock waits, plus what the hold adds.
    const std::vector<std::pair<stretched_lt::plan, std::uint64_t>> holds = {
        {{5, M::ack_bit, 30000}, 216},           // 3 clocks + 3 edges: inside quarter 1 (6 clocks)
        {{5, M::ack_bit, 39999}, 216},           // high just before the fourth edge, which counts
        {{5, M::ack_bit, 40000}, 217},           // high from the fourth edge on: the next counts
        {{5, 4, 120000}, 225},                   // 12 + 3 - 6 = 9 clocks, in a data bit
        {{62, M::ack_bit, 200000}, 2268},        // 20 clocks at the reset PRESC: nothing added
        {{62, M::ack_bit, 600000}, 2268},        // 60 + 3 = 63, quarter 1 exactly
        {{62, M::ack_bit, 610000}, 2269},
        {{0, M::ack_bit, 1}, 54},                // less than a clock: the wait every bit has
        {{0, M::ack_bit, 10000}, 55},            // the hold replaces the 2-clock wait
        {{0, M::ack_bit, 120000}, 66},
        {{1, M::ack_bit, 10000}, 82},
        {{2, M::ack_bit, 10000}, 109},
        {{0, 0, 10000, true}, 55},               // an idle bus: without the hold bit 0 takes 4, with it 7
        {{0, 3, 20000, true}, 54},               // bit 0 does not wait: 52, and 2 for the hold
    };
    std::vector<std::unique_ptr<stretched_lt>> held;
    for (std::size_t i = 0; i < holds.size(); ++i)
        held.push_back(std::make_unique<stretched_lt>(("held" + std::to_string(i)).c_str(),
                                                      holds[i].first));
    // Typed by hand. A START or STOP takes `low` clocks when SCL was low before it, and a START from
    // an idle bus `idle`; a WRITE or READ takes `byte`.
    struct row {
        std::uint32_t presc;
        std::uint64_t hold_ps, idle, low, byte;
    };
    const std::vector<row> table = {
        // PRESC = 0: the third edge is 3 clocks after SCL is high, quarter 1 is 1. A hold of half a
        // clock on an idle bus makes SCL low once, so the START waits as after any other command.
        {0, 0, 4, 6, 54}, {0, 5000, 6, 6, 54}, {0, 10000, 7, 7, 55}, {0, 20000, 8, 8, 56},
        {0, 30000, 9, 9, 57}, {0, 40000, 10, 10, 58},
        // PRESC = 1: quarter 1 is 2 clocks.
        {1, 0, 8, 9, 81}, {1, 5000, 9, 9, 81}, {1, 10000, 10, 10, 82}, {1, 20000, 11, 11, 83},
        {1, 30000, 12, 12, 84}, {1, 40000, 13, 13, 85},
        // PRESC = 2: quarter 1 is 3 clocks, as long as the third edge of a line nobody holds takes.
        {2, 0, 12, 12, 108}, {2, 5000, 12, 12, 108}, {2, 10000, 13, 13, 109}, {2, 20000, 14, 14, 110},
        {2, 30000, 15, 15, 111}, {2, 40000, 16, 16, 112},
        // PRESC = 5: quarter 1 is 6 clocks. A hold of 2 clocks is seen before it ends, of 3 as it
        // ends, of 4 one clock after.
        {5, 0, 24, 24, 216}, {5, 20000, 24, 24, 216}, {5, 30000, 24, 24, 216}, {5, 40000, 25, 25, 217},
        // PRESC = 62, the reset value: the same with 59, 60 and 61 clocks.
        {62, 0, 252, 252, 2268}, {62, 590000, 252, 252, 2268}, {62, 600000, 252, 252, 2268},
        {62, 610000, 253, 253, 2269},
    };
    std::vector<std::unique_ptr<matrix_lt>> matrix;
    for (std::size_t i = 0; i < table.size(); ++i)
        matrix.push_back(std::make_unique<matrix_lt>(("matrix" + std::to_string(i)).c_str(),
                                                     table[i].presc, table[i].hold_ps));
    fastest_lt fastest("fastest", sc_max_time());
    // Nine of these holds together are just past what 64 bits count: a sum that wraps is tiny.
    fastest_lt fastest_ninth("fastest_ninth", ticks(sc_max_time().value() / 9 + 1));
    run_ut ut("ut");
    reset_lt reset_at_lt("reset_at_lt");
    reset_ut reset_at_ut("reset_at_ut");
    equiv eq("eq");
    params_bench bad("bad");
    sc_start(at_edge(7000));

    using E = probe::ev;
    add_case("I2CM-01, I2CM-02, I2CM-04, I2CM-07, E6, R2: every command reaches every device at its "
             "edge; BUSY lasts the command's periods of 4 x (PRESC + 1) clocks plus, for each bit "
             "a slave stretches, what the longest hold adds; the lines are wired-AND (LT)", [&] {
        const evs want{{at_edge(4), E::start}, {at_edge(19), E::write}, {at_edge(132), E::read},
                       {at_edge(243), E::stop}};
        CHECK(kinds(timing.dev0) == want);
        CHECK(kinds(timing.dev1) == want);
        if (timing.dev0.events.size() == 4) {
            CHECK_EQ(timing.dev0.events[1].byte, std::uint8_t(0xA0));
            CHECK(timing.dev0.events[2].nack);
        }
        CHECK_EQ(timing.status15, BUSY | BUS_ACTIVE); // BUS_ACTIVE rises with BUSY
        CHECK_EQ(timing.status16, BUS_ACTIVE);
        CHECK_EQ(timing.status129, BUSY | BUS_ACTIVE);
        CHECK_EQ(timing.status130, BUS_ACTIVE); // dev0 acknowledged, dev1 did not: ACK
        CHECK_EQ(timing.rx240, 0u);
        CHECK_EQ(timing.rx241, 0x35u); // 0xF5 AND 0x3F
        CHECK_EQ(timing.status254, BUSY | BUS_ACTIVE);
        CHECK_EQ(timing.status255, 0u);
        CHECK(timing.faults.empty());
        const auto st = stats_of(*timing.i2cm);
        CHECK(has(st, "\"ip\":\"i2c_master\""));
        CHECK(has(st, "\"rung\":\"lt\""));
        CHECK(has(st, "\"starts\":1,\"stops\":1,\"byte_writes\":1,\"byte_reads\":1,\"completed\":4,"
                      "\"nacked_writes\":0,\"busy_cycles\":244,\"stretch_cycles\":4,"));
        CHECK(has(st, "\"saturated_stretches\":0}"));
        CHECK(fired(*timing.i2cm, "LT-I2C-BYTE-REPLY"));
        CHECK(has(st, "\"deviations\":[\"LT-I2C-BYTE-REPLY\"]"));
    });
    add_case("I2CM-02, I2CM-04, E6: a decoupled CPU's commands reach the device at their edges; the "
             "stretch and byte recorded while its accesses advance the engine are the ones the "
             "command uses (LT)", [&] {
        CHECK(kinds(ahead.dev0) ==
              (evs{{at_edge(4), E::start}, {at_edge(18), E::write}, {at_edge(129), E::read}}));
        CHECK_EQ(ahead.status126, BUSY | BUS_ACTIVE);
        CHECK_EQ(ahead.status127, BUS_ACTIVE);
        CHECK_EQ(ahead.rx, 0xC4u);
        CHECK(ahead.faults.empty());
        CHECK(has(stats_of(*ahead.i2cm), "\"lt_input_skew\":0,"));
    });
    add_case("I2CM-01, I2CM-03, I2CM-07: with no device on the bus a READ receives 0xFF and a WRITE "
             "is not acknowledged; with PRESC = 0 every bit waits 2 clocks for the synchroniser, but "
             "the first bit after reset, which finds SCL high (LT)", [&] {
        CHECK_EQ(empty.rx55, 0u);
        CHECK_EQ(empty.rx, 0xFFu);
        CHECK_EQ(empty.status109, BUSY);
        CHECK_EQ(empty.status110, BUSY | ACK_ERR); // 2 x (PRESC + 1) clocks early
        CHECK_EQ(empty.status, ACK_ERR);
        CHECK_EQ(empty.status119, BUSY | BUS_ACTIVE); // START cleared ACK_ERR as BUSY rose
        CHECK_EQ(empty.status120, BUS_ACTIVE);
        CHECK(empty.faults.empty());
        CHECK(has(stats_of(*empty.i2cm), "\"busy_cycles\":112,\"stretch_cycles\":0,"));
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
    add_case("I2CM-02, I2CM-07: a stretched bit's quarter 2 starts on the later of PRESC + 1 clocks "
             "after quarter 1 starts and the third rising edge after SCL is high; a hold inside "
             "quarter 1 adds nothing, and one replaces the PRESC < 2 wait, not adds to it (LT)", [&] {
        for (std::size_t i = 0; i < holds.size(); ++i) {
            const auto& p = holds[i].first;
            if (held[i]->clocks != holds[i].second)
                std::fprintf(stderr, "  PRESC = %u, bit %u held %llu ps%s: %llu clocks, want %llu\n",
                             p.presc, p.bit, (unsigned long long)p.hold, p.idle ? ", idle bus" : "",
                             (unsigned long long)held[i]->clocks, (unsigned long long)holds[i].second);
            CHECK_EQ(held[i]->clocks, holds[i].second);
            CHECK(held[i]->faults.empty());
        }
    });
    add_case("I2CM-02, I2CM-07, I2CM-08: START from idle, WRITE, READ, repeated START and STOP at "
             "PRESC 0, 1, 2, 5 and 62, each with no hold of SCL and with holds shorter than, equal to "
             "and longer than the wait without one: the clocks of each, and ACK_ERR loaded two "
             "quarters before BUSY falls (LT)", [&] {
        for (std::size_t i = 0; i < table.size(); ++i) {
            const row& r = table[i];
            const matrix_lt& m = *matrix[i];
            const std::vector<std::uint64_t> want{r.idle, r.byte, r.byte, r.low, r.low, r.idle};
            if (m.clocks != want) {
                std::fprintf(stderr, "  PRESC = %u, held %llu ps:", r.presc,
                             (unsigned long long)r.hold_ps);
                for (auto c : m.clocks) std::fprintf(stderr, " %llu", (unsigned long long)c);
                std::fprintf(stderr, "\n");
            }
            CHECK(m.clocks == want);
            CHECK_EQ(m.ack_lead, 2u * (r.presc + 1u));
            CHECK(m.faults.empty());
        }
    });
    add_case("I2CM-07: the timing every device gets with each command: quarters of PRESC + 1 clocks, "
             "the quarter-1 wait 2, 1 or 0, and SCL found high only by a START after reset or a "
             "STOP (LT)", [&] {
        for (const auto& m : matrix) {
            const std::vector<bool> high{true, false, false, false, false, true};
            CHECK_EQ(m->dev0.events.size(), high.size());
            for (std::size_t k = 0; k < m->dev0.events.size() && k < high.size(); ++k) {
                const M::bus_timing& t = m->dev0.events[k].timing;
                CHECK(t.clock == T);
                CHECK_EQ(t.quarter, m->presc + 1u);
                CHECK_EQ(t.q1_wait, m->presc == 0 ? 2u : m->presc == 1 ? 1u : 0u);
                CHECK_EQ(t.sync, 2u);
                CHECK_EQ(t.scl_high, bool(high[k]));
            }
        }
    });
    add_case("I2CM-02, I2CM-07: a stretch that adds more clocks than the "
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
        for (const fastest_lt* b : {&fastest, &fastest_ninth}) {
            CHECK(has(stats_of(*b->i2cm), "\"saturated_stretches\":1}"));
            CHECK(has(stats_of(*b->i2cm), "\"stretch_cycles\":8388607,"));
            CHECK_EQ(b->busy, BUSY);
        }
        CHECK_EQ(sc_report_handler::get_count("kalam/ip/i2c_master/stretch-saturated"), 6);
    });
    add_case("I2CM-07, I2CM-08: no report of either rung "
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
    add_case("RST-01: at LT every device hears at the reset edge, with no access after it, that the "
             "master let go of the bus; not when the bus was idle; at UT within the reset", [&] {
        const evs want{{at_edge(4), E::start},     {at_edge(18), E::write}, {at_edge(41), E::release},
                       {at_edge(46), E::start},    {at_edge(81), E::release},
                       {at_edge(87), E::start},    {at_edge(100), E::stop},
                       {at_edge(126), E::start},   {at_edge(161), E::release}};
        CHECK(kinds(reset_at_lt.dev0) == want);
        CHECK(kinds(reset_at_lt.dev1) == want);
        CHECK(reset_at_lt.faults.empty());
        for (const auto* d : {&reset_at_ut.dev0, &reset_at_ut.dev1})
            CHECK(kinds(*d) == (evs{{SC_ZERO_TIME, E::start}, {SC_ZERO_TIME, E::release},
                                    {SC_ZERO_TIME, E::start}, {SC_ZERO_TIME, E::stop}}));
        CHECK(reset_at_ut.faults.empty());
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
             "of PRESC + 1 clocks, quarter 1's wait of (2 - PRESC) clocks when PRESC < 2, the 2-flop "
             "synchroniser, and whether it finds SCL high, as it does after reset and after a "
             "STOP; UT gives a zero clock", [&] {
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
        // START, WRITE, READ, WRITE, STOP, six times: only each START finds SCL high.
        for (const probe* p : {&eq.lt_dev, &eq.ut_dev})
            for (const auto& e : p->events) CHECK_EQ(e.timing.scl_high, e.what == E::start);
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
