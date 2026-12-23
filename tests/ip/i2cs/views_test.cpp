// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views_test.cpp
// Created     : 2026-12-01
// Description : I2C slave UT and LT view tests.
// =============================================================================
// I2C slave UT and LT views on the I2C master's transaction-level bus, each with a CPU: the slave
// answers the master's commands with what it drives when the master samples; at LT every event
// lands on its clock edge (I2CS-09); an answer that a later reset or core write changes is a
// model fault; UT and LT give the same function; the parameters refuse unsupported values.
// Expected values are typed by hand from Spec v1.2.1 (section 9 I2C master and slave tables,
// I2CM-01 to I2CM-08, I2CS-01 to I2CS-09, TOP-02, TOP-03, RST-01) and Kalam IP contract 3 (C5, C8,
// C9).
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/i2cm/i2cm_views.hpp>
#include <kalam/ip/i2cs/i2cs_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <sstream>
#include <utility>
#include <vector>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace M = kalam::ip::i2cm;
namespace S = kalam::ip::i2cs;
namespace D = kalam::regs::generated;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false};
// I2C master registers and bits.
constexpr std::uint32_t CTRL = 0x00, PRESC = 0x04, CMD = 0x08, TXDATA = 0x0C, RXDATA = 0x10,
                        MSTATUS = 0x14;
constexpr std::uint32_t EN = 1u << 0;
constexpr std::uint32_t START = 1u << 0, STOP = 1u << 1, WRITE = 1u << 2, READ = 1u << 3,
                        NACK = 1u << 4;
constexpr std::uint32_t BUSY = 1u << 0, ACK_ERR = 1u << 1, BUS_ACTIVE = 1u << 2;
// I2C slave registers and bits.
constexpr std::uint32_t REG0 = 0x00, REG1 = 0x04, REG2 = 0x08, REG3 = 0x0C, REG5 = 0x14, REG6 = 0x18,
                        STATUS = 0x24;
constexpr std::uint32_t MW = 1u << 0, ADDRESSED = 1u << 1;

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }

scripted_control make_frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST, no_cycle - 1);
    for (const auto& [c, s] : changes) f.set_from(c, s);
    return f;
}

// One model fault in all: a command answered otherwise than the slave then drove SDA, at `cycle`.
bool one_mismatch(const sticky_fault_sink& f, std::uint64_t cycle) {
    return f.count() == 1u && f.first()->code == "answer-mismatch" &&
           f.first()->kind == fault_kind::model_fault && f.first()->cycle == cycle;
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

// ---- One transaction script for both rungs. ---------------------------------------------------

struct script_result {
    std::vector<std::uint32_t> status, rx;
    std::vector<std::uint32_t> slave; // REG2, REG3, STATUS after the master is done
};

// Write 0x5A, 0x5B from pointer 2; read REG5 and REG6 after a repeated START; address 0x43, which
// nobody answers. `poll`: wait for each command to end (LT); at UT it ends within its store.
void master_script(initiator& cpu, script_result& out, bool poll) {
    auto cmd = [&](std::uint32_t v) {
        cpu.write(CMD, v);
        if (poll) {
            wait(T);
            while (cpu.read(MSTATUS) & BUSY) wait(T);
            wait(T);
        }
        out.status.push_back(cpu.read(MSTATUS));
        if (poll) wait(T);
    };
    auto tx = [&](std::uint8_t b) {
        cpu.write(TXDATA, b);
        if (poll) wait(T);
        cmd(WRITE);
    };
    auto rx = [&](std::uint32_t v) {
        cmd(v);
        out.rx.push_back(cpu.read(RXDATA));
        if (poll) wait(T);
    };
    cmd(START);
    tx(0x42 << 1);
    tx(0x02);
    tx(0x5A);
    tx(0x5B);
    cmd(STOP);
    cmd(START);
    tx(0x42 << 1);
    tx(0x05);
    cmd(START);
    tx((0x42 << 1) | 1);
    rx(READ);
    rx(READ | NACK);
    cmd(STOP);
    cmd(START);
    tx(0x43 << 1);
    cmd(STOP);
}

void slave_readback(initiator& cpu, script_result& out, bool poll) {
    for (std::uint32_t off : {REG2, REG3, STATUS}) {
        out.slave.push_back(cpu.read(off));
        if (poll) wait(T);
    }
}

// ---- LT: the master and the slave, each with a CPU at kernel time. --------------------------

struct pair_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> i2cm;
    std::unique_ptr<S::lt> i2cs;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    sc_event done;
    std::uint32_t mstatus128 = 99, status114 = 99, status115 = 99;
    script_result out;
    explicit pair_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cs = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame, faults, T);
        i2cm->bus(i2cs->i2c);
        mcpu.socket.bind(i2cm->socket);
        scpu.socket.bind(i2cs->socket);
        SC_THREAD(master);
        SC_THREAD(slave);
    }
    void master() {
        wait_until(at_edge(1));
        mcpu.write(PRESC, 2); // cycle 1: Q = 3 clocks, a bit is 12
        wait(T);
        mcpu.write(CTRL, EN);
        wait(T);
        mcpu.write(CMD, START); // cycle 3: edge 4; SDA falls at q2 = 10, SCL at 13; ends at 16
        wait_until(at_edge(17));
        mcpu.write(TXDATA, 0x42 << 1);
        wait(T);
        // Cycle 18: edge 19. Bit 7's SCL fall at 19 + 84 + 9 = 112 is acted on at 115; the master
        // samples the ACK at q2 of bit 8 (121) through 2 flops: the slave's drive in cycle 118.
        mcpu.write(CMD, WRITE);
        wait_until(at_edge(128));
        mstatus128 = mcpu.read(MSTATUS); // ends at 127: acknowledged
        wait(T);
        // The rest polls; the first START and address byte run again.
        mcpu.write(CMD, STOP);
        wait(T);
        while (mcpu.read(MSTATUS) & BUSY) wait(T);
        wait(T);
        master_script(mcpu, out, true);
        done.notify();
    }
    void slave() {
        wait_until(at_edge(1));
        scpu.write(REG5, 0xC1);
        wait(T);
        scpu.write(REG6, 0x38);
        wait_until(at_edge(114));
        status114 = scpu.read(STATUS);
        wait(T);
        status115 = scpu.read(STATUS);
        wait(done);
        wait(T);
        slave_readback(scpu, out, true);
    }
};

// ---- LT: a READ that starts before the slave captures its byte. ------------------------------
// The slave captures a byte Q - 3 edges before the command that acknowledged it ends (the ACK
// bit's SCL fall is at end - Q, acted on 3 edges later). The I2C master starts its next command at
// least one edge after the last ends, so that needs Q < 2, and with Q < 2 the slave is too slow to
// acknowledge its address: the I2C master never meets this case. Another master on the same
// interface can: this one uses Q = 2 (a bit is 8 clocks) and starts each command on the edge the
// last one ends.

struct driver final : sc_module {
    sc_port<M::i2c_device_if> bus{"bus"};
    explicit driver(sc_module_name n) : sc_module(n) {}
};

// How the run ends. `access`: a STATUS read at 300. `settle`: the platform's settle at 300, with no
// slave access, so only the settle can report the changed byte. `ahead`: a STATUS read made at 237
// for cycle 247 (temporal decoupling), which applies the capture edge before simulated time reaches
// it, so only that access can report it at once (`at_once`).
enum class finish { access, settle, ahead };

struct late_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> i2cs;
    driver master{"master"};
    initiator scpu{"scpu"};
    const finish how;
    const std::uint64_t let_go; // the master is reset on this edge (0: never)
    const bool slave_first;     // on that edge the slave is settled before the master lets go
    std::uint8_t got = 0xAA;    // the READ's answer
    std::string at_once;        // statistics right after the `ahead` read
    late_lt(sc_module_name n, finish f, std::uint64_t reset_edge = 0, bool slave = false)
        : sc_module(n), how(f), let_go(reset_edge), slave_first(slave) {
        i2cs = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame, faults, T);
        master.bus.bind(i2cs->i2c);
        scpu.socket.bind(i2cs->socket);
        SC_THREAD(run_master);
        SC_THREAD(slave);
    }
    void run_master() {
        const M::bus_timing t{T, 2, 0, 2};
        wait_until(at_edge(5));
        master.bus->start(SC_ZERO_TIME, t); // edges 5 to 13
        wait_until(at_edge(13));
        master.bus->write(0x42 << 1, SC_ZERO_TIME, t); // to 85
        wait_until(at_edge(85));
        master.bus->write(0x00, SC_ZERO_TIME, t); // pointer 0; to 157
        wait_until(at_edge(157));
        master.bus->start(SC_ZERO_TIME, t); // to 165
        wait_until(at_edge(165));
        // To 237. The ACK bit's SCL fall (235) is acted on at 238, which captures REG0.
        master.bus->write((0x42 << 1) | 1, SC_ZERO_TIME, t);
        wait_until(at_edge(237));
        got = master.bus->read(true, SC_ZERO_TIME, t).data; // first sample: cycle 241 - 3 = 238
        if (!let_go) return;
        wait_until(at_edge(let_go));
        if (slave_first) i2cs->settle(sc_time_stamp());
        master.bus->release(SC_ZERO_TIME);
        i2cs->settle(sc_time_stamp()); // the platform's, when the run ends on this edge
        at_once = stats_of(*i2cs);
    }
    void slave() {
        wait_until(at_edge(1));
        scpu.write(REG0, 0x0F);
        wait_until(at_edge(237));
        scpu.write(REG0, 0xF0); // stored on edge 238, the capture edge: the slave sends 0xF0
        if (how == finish::ahead) {
            wait(SC_ZERO_TIME); // after the master's READ at 237
            scpu.read(STATUS, T * 10.0);
            at_once = stats_of(*i2cs);
            return;
        }
        wait_until(at_edge(300));
        if (how == finish::settle)
            i2cs->settle(sc_time_stamp());
        else
            scpu.read(STATUS);
    }
};

// ---- LT: a reset around and inside a READ and the WRITE before it. ---------------------------
// The same master as above, so the same edges: the address byte with R from 165, its ACK sampled in
// cycle 230; the READ from 237, its bits sampled in cycles 238, 246, ... 294. REG0 = 0x0F. The bytes
// expected are what SDA carries at those samples.

struct reset_lt final : sc_module {
    struct plan {
        std::uint64_t reset = 0;    // reset asserted from this cycle, for 3 cycles (0: none)
        std::uint64_t told = 0;     // published in this cycle; 0: before the run
        std::uint64_t power_on = 1; // the power-on reset lasts this many cycles
        bool store = true;          // the core stores REG0 = 0x0F after it, or makes no access
        bool watch = false;         // settle at edges 256 and 257 too, and count the faults
        bool talk = false;          // the master sends a byte while the slave sends its own
    };
    const plan how;
    scripted_control frame;
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> i2cs;
    driver master{"master"};
    initiator scpu{"scpu"};
    bool acked = false;      // the address byte with R
    std::uint8_t got = 0xAA; // the READ's answer
    std::uint64_t faults256 = 99, faults257 = 99;
    reset_lt(sc_module_name n, const plan& p)
        : sc_module(n), how(p), frame(RST, p.told ? p.told : no_cycle - 1) {
        frame.set_from(p.power_on, RUN);
        if (p.reset && !p.told) script_reset();
        i2cs = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame, faults, T);
        master.bus.bind(i2cs->i2c);
        scpu.socket.bind(i2cs->socket);
        SC_THREAD(run_master);
        if (p.store) SC_THREAD(slave);
        if (p.told) SC_THREAD(tell);
    }
    void script_reset() {
        frame.set_from(how.reset, RST);
        frame.set_from(how.reset + 3, RUN);
    }
    void tell() {
        wait_until(at_edge(how.told));
        wait(SC_ZERO_TIME); // after the master's call in this cycle
        script_reset();
        frame.publish_through(no_cycle - 1);
    }
    void run_master() {
        const M::bus_timing t{T, 2, 0, 2};
        wait_until(at_edge(5));
        master.bus->start(SC_ZERO_TIME, t);
        wait_until(at_edge(13));
        master.bus->write(0x42 << 1, SC_ZERO_TIME, t);
        wait_until(at_edge(85));
        master.bus->write(0x00, SC_ZERO_TIME, t);
        wait_until(at_edge(157));
        master.bus->start(SC_ZERO_TIME, t);
        wait_until(at_edge(165));
        acked = master.bus->write((0x42 << 1) | 1, SC_ZERO_TIME, t).ack;
        wait_until(at_edge(237));
        if (how.talk)
            acked = master.bus->write(0xFF, SC_ZERO_TIME, t).ack;
        else
            got = master.bus->read(true, SC_ZERO_TIME, t).data;
        if (how.watch) {
            wait_until(at_edge(256));
            i2cs->settle(sc_time_stamp());
            faults256 = faults.count();
            wait_until(at_edge(257));
            i2cs->settle(sc_time_stamp());
            faults257 = faults.count();
        }
        wait_until(at_edge(400));
        i2cs->settle(sc_time_stamp()); // nothing else reaches the slave after the READ
    }
    void slave() {
        wait_until(at_edge(how.power_on));
        scpu.write(REG0, 0x0F);
    }
};

// ---- LT: the chip is reset inside a transaction between its own two blocks (RST-01). ----------

// The master and the slave share the reset, and firmware starts again after it. As on the platform,
// the controls are published cycle by cycle and both blocks are settled at every edge.
struct warm_reset_lt final : sc_module {
    const std::uint64_t reset; // the first of 3 reset cycles
    const bool slave_first;    // the block settled first
    const unsigned pause;      // clocks from the reset's end to the new transaction
    scripted_control frame{RST, 0};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> i2cm;
    std::unique_ptr<S::lt> i2cs;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    std::uint64_t cycle = 0;
    bool cut = false, nacked = false, finished = false;
    bool quiet = true; // after the reset the slave saw nothing until the new transaction
    std::uint32_t got0 = 0xAA, got1 = 0xAA;
    std::uint32_t running = 0, cut_in = 0; // the command in progress, and the one the reset ended
    warm_reset_lt(sc_module_name n, std::uint64_t reset_cycle, bool slave, unsigned clocks)
        : sc_module(n), reset(reset_cycle), slave_first(slave), pause(clocks) {
        frame.set_from(1, RUN);
        frame.set_from(reset, RST);
        frame.set_from(reset + 3, RUN);
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cs = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame, faults, T);
        i2cm->bus(i2cs->i2c);
        mcpu.socket.bind(i2cm->socket);
        scpu.socket.bind(i2cs->socket);
        SC_THREAD(script);
    }
    // To the next cycle; false when the reset starts in it.
    bool tick() {
        wait(T);
        ++cycle;
        if (slave_first) i2cs->settle(sc_time_stamp());
        i2cm->settle(sc_time_stamp());
        if (!slave_first) i2cs->settle(sc_time_stamp());
        frame.publish_through(cycle);
        return cycle != reset;
    }
    bool command(std::uint32_t v) {
        mcpu.write(CMD, v);
        running = v;
        std::uint32_t status;
        do {
            if (!tick()) return false;
            status = mcpu.read(MSTATUS);
        } while (status & BUSY);
        running = 0;
        if (status & ACK_ERR) nacked = true;
        return tick();
    }
    bool byte(std::uint8_t b) {
        mcpu.write(TXDATA, b);
        return tick() && command(WRITE);
    }
    // Read REG0 = 0x0F and REG1 = 0x35 at PRESC 2: the master acknowledges the first byte.
    bool transaction() {
        scpu.write(REG0, 0x0F);
        mcpu.write(PRESC, 2);
        if (!tick()) return false;
        scpu.write(REG1, 0x35);
        mcpu.write(CTRL, EN);
        if (!tick()) return false;
        if (!(command(START) && byte(0x42 << 1) && byte(0x00) && command(START) &&
              byte((0x42 << 1) | 1) && command(READ)))
            return false;
        got0 = mcpu.read(RXDATA);
        if (!(tick() && command(READ | NACK))) return false;
        got1 = mcpu.read(RXDATA);
        return tick() && command(STOP);
    }
    void script() {
        tick();
        cut = !transaction();
        cut_in = running;
        while (cycle < reset + 3) tick();
        for (unsigned i = 0; i < pause; ++i) {
            if (scpu.read(STATUS) || i2cs->functional_core().bus_logic().sda_oe) quiet = false;
            tick();
        }
        got0 = got1 = 0xAA;
        nacked = false;
        finished = transaction();
    }
    bool right() const {
        return cut && quiet && finished && !nacked && got0 == 0x0F && got1 == 0x35 &&
               faults.empty();
    }
};

// The master alone is reset, in the address byte: a slave on another reset keeps its state.
struct master_reset_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> i2cs;
    driver master{"master"};
    bool told_ack = false, acked = false;
    S::bus_state let_go;
    S::counts at44, at45, before_restart, at_end;
    S::bus_state at122;
    explicit master_reset_lt(sc_module_name n) : sc_module(n) {
        i2cs = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame, faults, T);
        master.bus.bind(i2cs->i2c);
        SC_THREAD(run);
    }
    void run() {
        const M::bus_timing after_reset{T, 2, 0, 2, true}, t{T, 2, 0, 2};
        const auto& core = i2cs->functional_core();
        wait_until(at_edge(5));
        master.bus->start(SC_ZERO_TIME, after_reset);
        wait_until(at_edge(13));
        told_ack = master.bus->write(0x42 << 1, SC_ZERO_TIME, t).ack; // the ACK bit from 77
        wait_until(at_edge(40));
        master.bus->release(T * 2.0); // at 42
        wait_until(at_edge(44));
        i2cs->settle(sc_time_stamp());
        at44 = core.counted();
        wait_until(at_edge(45));
        i2cs->settle(sc_time_stamp());
        at45 = core.counted();
        wait_until(at_edge(120));
        i2cs->settle(sc_time_stamp());
        let_go = core.bus_logic();
        before_restart = core.counted();
        master.bus->start(SC_ZERO_TIME, after_reset);
        wait_until(at_edge(122));
        i2cs->settle(sc_time_stamp());
        at122 = core.bus_logic();
        wait_until(at_edge(128));
        acked = master.bus->write(0x42 << 1, SC_ZERO_TIME, t).ack;
        wait_until(at_edge(250));
        i2cs->settle(sc_time_stamp());
        at_end = core.counted();
    }
};

// UT: the master alone is reset between two commands.
struct master_reset_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<M::ut> i2cm;
    std::unique_ptr<S::ut> i2cs;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    S::bus_state held, let_go;
    S::counts before_stop, after_stop;
    std::uint32_t status = 99;
    explicit master_reset_ut(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::ut>("i2cm0", D::soc_i2cm0, manifest_identity(), faults);
        i2cs = std::make_unique<S::ut>("i2cs0", D::soc_i2cs0, manifest_identity(), faults);
        i2cm->bus(i2cs->i2c);
        mcpu.socket.bind(i2cm->socket);
        scpu.socket.bind(i2cs->socket);
        SC_THREAD(script);
    }
    void script() {
        const auto& core = i2cs->functional_core();
        i2cm->reset();
        i2cs->reset();
        mcpu.write(CTRL, EN);
        mcpu.write(CMD, START);
        held = core.bus_logic();
        i2cm->reset();
        let_go = core.bus_logic();
        mcpu.write(CTRL, EN);
        mcpu.write(CMD, START);
        mcpu.write(TXDATA, 0x42 << 1);
        mcpu.write(CMD, WRITE);
        status = scpu.read(STATUS);
        // After a START both lines are low, and the reset raises both. A STOP then first pulls SDA
        // low while SCL is high: the slave sees a START, then the STOP.
        mcpu.write(CMD, START);
        i2cm->reset();
        before_stop = core.counted();
        mcpu.write(CTRL, EN);
        mcpu.write(CMD, STOP);
        after_stop = core.counted();
    }
};

// ---- LT: PRESC = 1, where quarter 1 of a bit that releases SCL waits 1 clock (I2CM-07). ------

struct wait_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> i2cm;
    std::unique_ptr<S::lt> i2cs;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    std::uint32_t mstatus96 = 99, status86 = 99, status87 = 99;
    std::uint64_t starts10 = 99, starts11 = 99;
    explicit wait_lt(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cs = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame, faults, T);
        i2cm->bus(i2cs->i2c);
        mcpu.socket.bind(i2cm->socket);
        scpu.socket.bind(i2cs->socket);
        SC_THREAD(master);
        SC_THREAD(slave);
    }
    // Q = 2, W = 1: a bit is 9 clocks; q1 at +2, q2 at +5, q3 at +7.
    void master() {
        wait_until(at_edge(1));
        mcpu.write(PRESC, 1);
        wait(T);
        mcpu.write(CTRL, EN);
        wait(T);
        mcpu.write(CMD, START); // cycle 3: SCL is high after reset, no wait: edges 4 to 12
        wait(T);
        mcpu.write(TXDATA, 0x42 << 1);
        wait_until(at_edge(13));
        // Edges 14 to 95. Bit 7's SCL fall at 14 + 63 + 7 = 84 is acted on at 87; the ACK is
        // sampled at q2 of bit 8 (91) through 2 flops: the slave's drive in cycle 88.
        mcpu.write(CMD, WRITE);
        wait_until(at_edge(96));
        mstatus96 = mcpu.read(MSTATUS);
    }
    void slave() {
        // SDA falls at q2 of the START, 4 + 2 + 2 = 8: acted on at 11.
        wait_until(at_edge(10));
        scpu.read(STATUS);
        starts10 = i2cs->functional_core().counted().starts;
        wait(T);
        scpu.read(STATUS);
        starts11 = i2cs->functional_core().counted().starts;
        wait_until(at_edge(86));
        status86 = scpu.read(STATUS);
        wait(T);
        status87 = scpu.read(STATUS);
    }
};

// ---- LT: calls that do not fit the slave's clock are model faults. --------------------------

struct misfit_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink clock_faults, edge_faults, release_faults;
    std::unique_ptr<S::lt> other_clock, off_edge, off_release;
    driver a{"a"}, b{"b"}, c{"c"};
    explicit misfit_lt(sc_module_name n) : sc_module(n) {
        other_clock = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame,
                                              clock_faults, T);
        off_edge = std::make_unique<S::lt>("i2cs1", D::soc_i2cs0, manifest_identity(), frame,
                                           edge_faults, T);
        off_release = std::make_unique<S::lt>("i2cs2", D::soc_i2cs0, manifest_identity(), frame,
                                              release_faults, T);
        a.bus.bind(other_clock->i2c);
        c.bus.bind(off_release->i2c);
        b.bus.bind(off_edge->i2c);
        SC_THREAD(run);
    }
    void run() {
        wait_until(at_edge(5));
        a.bus->start(SC_ZERO_TIME, M::bus_timing{T * 2.0, 3, 0, 2});
        b.bus->start(T / 2.0, M::bus_timing{T, 3, 0, 2});
        c.bus->release(T / 2.0);
    }
};

// ---- UT: the same script; each command runs within the master's store. ---------------------

struct pair_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<M::ut> i2cm;
    std::unique_ptr<S::ut> i2cs;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    std::uint32_t mstatus_first = 99, status_first = 99, status_stop = 99;
    script_result out;
    explicit pair_ut(sc_module_name n) : sc_module(n) {
        i2cm = std::make_unique<M::ut>("i2cm0", D::soc_i2cm0, manifest_identity(), faults);
        i2cs = std::make_unique<S::ut>("i2cs0", D::soc_i2cs0, manifest_identity(), faults);
        i2cm->bus(i2cs->i2c);
        mcpu.socket.bind(i2cm->socket);
        scpu.socket.bind(i2cs->socket);
        SC_THREAD(script);
    }
    void script() {
        i2cm->reset();
        i2cs->reset();
        scpu.write(REG5, 0xC1);
        scpu.write(REG6, 0x38);
        mcpu.write(PRESC, 2);
        mcpu.write(CTRL, EN);
        mcpu.write(CMD, START);
        mcpu.write(TXDATA, 0x42 << 1);
        mcpu.write(CMD, WRITE);
        mstatus_first = mcpu.read(MSTATUS);
        status_first = scpu.read(STATUS);
        mcpu.write(CMD, STOP);
        status_stop = scpu.read(STATUS); // the STOP is acted on within the master's call
        master_script(mcpu, out, false);
        slave_readback(scpu, out, false);
    }
};

// ---- Parameters: unsupported values are refused at end of elaboration. ---------------------

struct params_bench final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> a;
    std::unique_ptr<S::ut> b, c, d;
    explicit params_bench(sc_module_name n) : sc_module(n) {
        a = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame, faults, T);
        b = std::make_unique<S::ut>("i2cs1", D::soc_i2cs0, manifest_identity(), faults);
        c = std::make_unique<S::ut>("i2cs2", D::soc_i2cs0, manifest_identity(), faults);
        d = std::make_unique<S::ut>("i2cs3", D::soc_i2cs0, manifest_identity(), faults);
    }
};

bool only_refusal(const view_base& v, const char* param) {
    return v.refusals().size() == 1 && v.refusals().front().find(param) != std::string::npos;
}

// ---- LT: the edges the slave acts on, at one PRESC of the real master (I2CM-07, I2CS-09). ----

struct edges_lt final : sc_module {
    const std::uint32_t presc;
    scripted_control frame{RST, no_cycle - 1};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> i2cm;
    std::unique_ptr<S::lt> i2cs;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    // Clocks from each command's first edge to the edge the slave acts on it: START after reset,
    // the address byte with W, repeated START, STOP, START after the STOP.
    std::vector<std::uint64_t> acted;
    bool nack = false; // the master's ACK_ERR after the address byte
    edges_lt(sc_module_name n, std::uint32_t p) : sc_module(n), presc(p) {
        frame.set_from(1, RUN);
        i2cm = std::make_unique<M::lt>("i2cm0", D::soc_i2cm0, manifest_identity(), frame, faults, T);
        i2cs = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame, faults, T);
        i2cm->bus(i2cs->i2c);
        mcpu.socket.bind(i2cm->socket);
        scpu.socket.bind(i2cs->socket);
        SC_THREAD(script);
    }
    std::uint64_t events() {
        scpu.read(STATUS); // applies every edge up to now
        const auto& c = i2cs->functional_core().counted();
        return c.starts + c.stops + c.address_matches;
    }
    void script() {
        wait_until(at_edge(1));
        mcpu.write(PRESC, presc);
        wait(T);
        mcpu.write(TXDATA, 0x42 << 1);
        wait(T);
        mcpu.write(CTRL, EN);
        wait(T);
        for (std::uint32_t cmd : {START, WRITE, START, STOP, START}) {
            const std::uint64_t before = events();
            mcpu.write(CMD, cmd); // the command's first edge is the next one
            std::uint64_t n = 0;
            wait(T);
            while (events() == before && n < 1000) {
                wait(T);
                ++n;
            }
            acted.push_back(n);
            std::uint32_t status;
            while ((status = mcpu.read(MSTATUS)) & BUSY) wait(T);
            if (cmd == WRITE) nack = status & ACK_ERR;
            wait(8 * T); // the slave has acted on the command's last line change
        }
    }
};

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
    broker.set_preset_cci_value("bad.i2cs0.clock_stretch", cci::cci_value(true));
    broker.set_preset_cci_value("bad.i2cs1.synchronizer_stages", cci::cci_value(3u));
    broker.set_preset_cci_value("bad.i2cs2.address_reset", cci::cci_value(0x50u));
    broker.set_preset_cci_value("bad.i2cs3.external_write_wins", cci::cci_value(false));

    pair_lt lt("lt");
    late_lt late("late", finish::access);
    late_lt late_settle("late_settle", finish::settle);
    late_lt late_ahead("late_ahead", finish::ahead);
    std::vector<std::unique_ptr<late_lt>> let_go; // the edge before the sample's use, that edge, the next
    for (const std::uint64_t k : {240u, 241u, 242u})
        for (const bool slave : {false, true})
            let_go.push_back(std::make_unique<late_lt>(
                ("let_go" + std::to_string(k) + (slave ? "s" : "m")).c_str(), finish::access, k, slave));
    pair_ut ut("ut");
    reset_lt calm("calm", {});
    reset_lt long_power_on("long_power_on", {0, 0, 4});
    reset_lt quiet("quiet", {0, 0, 4, false}); // no core access: the edge count must be right alone
    // Known before the run: the byte against the reset's first cycle.
    const std::pair<std::uint64_t, unsigned> known[] = {{237, 0xFF}, {238, 0x7F}, {245, 0x7F},
                                                        {246, 0x3F}, {250, 0x3F}, {253, 0x3F},
                                                        {254, 0x1F}, {261, 0x1F}, {262, 0x0F}};
    std::vector<std::unique_ptr<reset_lt>> cut;
    for (const auto& k : known)
        cut.push_back(std::make_unique<reset_lt>(("cut" + std::to_string(k.first)).c_str(),
                                                 reset_lt::plan{k.first, 0, 1}));
    // Known only after the command was answered.
    reset_lt late250("late250", {250, 237, 1});
    reset_lt late262("late262", {262, 237, 1});
    reset_lt watched("watched", {250, 237, 1, true, true});
    reset_lt both_talk("both_talk", {0, 0, 1, true, false, true});
    reset_lt ack229("ack229", {229, 0, 1});
    reset_lt ack230("ack230", {230, 0, 1});
    reset_lt late_ack229("late_ack229", {229, 165, 1});
    // Reset cycles through the whole transaction, from its first START to its STOP, with the new one
    // at once or after every line change of the old one would be over.
    std::vector<std::unique_ptr<warm_reset_lt>> warm;
    for (std::uint64_t k = 5; k <= 600; ++k)
        warm.push_back(std::make_unique<warm_reset_lt>(("warm" + std::to_string(k)).c_str(), k,
                                                       k % 2 == 0, k % 4 < 2 ? 0u : 130u));
    master_reset_lt alone("alone");
    master_reset_ut alone_ut("alone_ut");
    edges_lt edges0("edges0", 0), edges1("edges1", 1), edges2("edges2", 2), edges5("edges5", 5);
    wait_lt waits("waits");
    misfit_lt misfit("misfit");
    params_bench bad("bad");
    sc_start(at_edge(20000));

    // The bytes and statuses the script must give, typed by hand.
    const std::vector<std::uint32_t> want_status = {
        BUS_ACTIVE,                                                  // START
        BUS_ACTIVE, BUS_ACTIVE, BUS_ACTIVE, BUS_ACTIVE,              // address, pointer, 2 bytes
        0,                                                           // STOP
        BUS_ACTIVE, BUS_ACTIVE, BUS_ACTIVE, BUS_ACTIVE, BUS_ACTIVE,  // START, 2 bytes, START, addr
        BUS_ACTIVE, BUS_ACTIVE,                                      // READ, READ with NACK
        0,                                                           // STOP
        BUS_ACTIVE, ACK_ERR | BUS_ACTIVE,                            // START; 0x43 is not answered
        ACK_ERR};                                                    // STOP
    const std::vector<std::uint32_t> want_rx = {0xC1, 0x38};
    const std::vector<std::uint32_t> want_slave = {0x5A, 0x5B, MW};

    add_case("I2CS-01 to I2CS-05, I2CS-08, I2CS-09, TOP-03 at LT: the slave answers the master's "
             "commands; ADDRESSED rises on the edge that acts on the address byte's last SCL fall; the "
             "edge on which a read moves the pointer is the only provisional label", [&] {
        CHECK_EQ(lt.status114, 0u);
        CHECK_EQ(lt.status115, ADDRESSED);
        CHECK_EQ(lt.mstatus128, BUS_ACTIVE); // the ACK: no ACK_ERR
        CHECK(lt.out.status == want_status);
        CHECK(lt.out.rx == want_rx);
        CHECK(lt.out.slave == want_slave);
        // From construction, in a view that no bus command reached, and after the script.
        CHECK(has(stats_of(*bad.a), "\"deviations\":[\"PROVISIONAL-I2C-SLAVE-READ-POINTER\"]"));
        CHECK(fired(*lt.i2cs, "PROVISIONAL-I2C-SLAVE-READ-POINTER"));
        CHECK(!fired(*lt.i2cs, "PROVISIONAL-I2C-SLAVE-EDGES"));
        CHECK(fired(*lt.i2cs, "LT-I2C-SLAVE-ANSWER-AT-START"));
        CHECK(!fired(*lt.i2cs, "LT-I2C-SLAVE-LATE-LOAD"));
        CHECK(lt.faults.empty());
        const auto st = stats_of(*lt.i2cs);
        CHECK(has(st, "\"rung\":\"lt\""));
        CHECK(has(st, "\"bus_commands\":20,\"starts\":5,\"stops\":4,\"address_matches\":4,"
                      "\"other_addresses\":1,\"pointer_bytes\":2,\"bytes_written\":2,"
                      "\"bytes_sent\":2,\"master_nacks\":1,\"discarded_bytes\":0,"
                      "\"external_write_wins\":0,\"master_wrote_set_wins\":0,"
                      "\"answer_mismatches\":0"));
    });
    add_case("LT-I2C-SLAVE-LATE-LOAD: a READ that starts before the slave captures its byte is "
             "declared; a core write that changes the byte is one model fault, at the first of the "
             "master's samples that differs", [&] {
        CHECK(fired(*late.i2cs, "LT-I2C-SLAVE-LATE-LOAD"));
        // A legal bus: the slave changes SDA only while SCL is low, so it sees no condition of its own.
        CHECK(has(stats_of(*late.i2cs), "\"starts\":2,\"stops\":0,\"address_matches\":2,"));
        CHECK(has(stats_of(*late.i2cs), "\"bytes_written\":0,\"bytes_sent\":1,"));
        CHECK(has(stats_of(*late.i2cs), "\"answer_mismatches\":1"));
        const auto& loads = late.i2cs->functional_core().loads();
        CHECK(!loads.empty() && loads.back().edge == 238u && loads.back().byte == 0xF0u);
        CHECK_EQ(unsigned(late.got), 0x0Fu);
        CHECK(one_mismatch(late.faults, 238)); // bit 7: answered 0, and 0xF0 drives 1
        CHECK(has(stats_of(*late.i2cs), "\"model_faults\":1,"));
    });
    add_case("LT-I2C-SLAVE-LATE-LOAD at the platform's final settle: with no slave access or bus "
             "call after the capture, the settle reports and counts the changed byte", [&] {
        CHECK_EQ(unsigned(late_settle.got), 0x0Fu);
        const auto& loads = late_settle.i2cs->functional_core().loads();
        CHECK(!loads.empty() && loads.back().edge == 238u && loads.back().byte == 0xF0u);
        CHECK(has(stats_of(*late_settle.i2cs), "\"answer_mismatches\":1"));
        CHECK(one_mismatch(late_settle.faults, 238));
    });
    add_case("LT-I2C-SLAVE-LATE-LOAD ahead of simulated time: an access whose cycle lies past the "
             "capture edge reports and counts the changed byte before it returns", [&] {
        CHECK_EQ(unsigned(late_ahead.got), 0x0Fu);
        CHECK(has(late_ahead.at_once, "\"answer_mismatches\":1"));
        CHECK(one_mismatch(late_ahead.faults, 238));
    });
    add_case("RST-01, TOP-03 at LT: a wrong answer for a sample that the master uses on its reset edge "
             "or before is reported, and one for a later edge is not, whichever of the two blocks is "
             "settled first", [&] {
        for (const auto& b : let_go) { // the first bit is wrong; the master uses it on edge 241
            const bool used = b->let_go >= 241;
            CHECK_EQ(unsigned(b->got), 0x0Fu);
            CHECK(has(b->at_once, used ? "\"answer_mismatches\":1" : "\"answer_mismatches\":0"));
            CHECK(has(stats_of(*b->i2cs), used ? "\"answer_mismatches\":1" : "\"answer_mismatches\":0"));
            CHECK(used ? one_mismatch(b->faults, 238) : b->faults.empty());
        }
        CHECK_EQ(let_go.size(), 6u);
    });
    add_case("LT-I2C-SLAVE-LATE-LOAD is not declared for a WRITE: one sent while the slave sends its "
             "own byte is not acknowledged, and nothing is reported", [&] {
        const auto& loads = both_talk.i2cs->functional_core().loads();
        CHECK(!loads.empty() && loads.back().edge == 238u && loads.back().byte == 0x0Fu);
        CHECK(!both_talk.acked);
        CHECK(!fired(*both_talk.i2cs, "LT-I2C-SLAVE-LATE-LOAD"));
        CHECK(both_talk.faults.empty());
    });
    add_case("RST-01 at LT: after a power-on reset of 1 or of 4 cycles a READ answers the register, "
             "and nothing is reported, with or without a core access before it", [&] {
        for (const auto* b : {&calm, &long_power_on, &quiet}) {
            CHECK(b->acked);
            CHECK_EQ(unsigned(b->got), b->how.store ? 0x0Fu : 0x00u);
            CHECK(b->faults.empty());
            CHECK(has(stats_of(*b->i2cs), "\"answer_mismatches\":0"));
        }
    });
    add_case("RST-01, TOP-02 at LT: a reset known when a READ starts gives the master the levels SDA "
             "carries at its samples: the slave's bits before the reset edge, a released line from it "
             "on", [&] {
        for (std::size_t i = 0; i < cut.size(); ++i) {
            if (cut[i]->got != known[i].second)
                std::fprintf(stderr, "  reset in cycle %llu: 0x%02X, want 0x%02X\n",
                             (unsigned long long)known[i].first, cut[i]->got, known[i].second);
            CHECK_EQ(unsigned(cut[i]->got), known[i].second);
            CHECK(cut[i]->faults.empty());
            CHECK(has(stats_of(*cut[i]->i2cs), "\"answer_mismatches\":0"));
        }
    });
    add_case("RST-01 at LT: a reset published after a READ started cannot change the answer; the "
             "settle reports it as one model fault at the first sample that differs, and a reset "
             "after the last bit that differs reports nothing", [&] {
        CHECK_EQ(unsigned(late250.got), 0x0Fu);
        CHECK(one_mismatch(late250.faults, 254)); // bit 5: answered 0, and the line is released
        CHECK_EQ(watched.faults256, 0u); // the master uses that sample on edge 257
        CHECK_EQ(watched.faults257, 1u);
        CHECK(has(stats_of(*late250.i2cs), "\"model_faults\":1,"));
        CHECK(has(stats_of(*late250.i2cs), "\"answer_mismatches\":1"));
        CHECK_EQ(unsigned(late262.got), 0x0Fu);
        CHECK(late262.faults.empty()); // the four bits left are 1, as a released line reads
    });
    add_case("RST-01, I2CS-01 at LT: a reset before the master samples the ACK of a byte: known when "
             "the WRITE starts it is a NACK, published later it is one model fault", [&] {
        CHECK(!ack229.acked);       // edge 230 resets; the ACK is sampled in cycle 230
        CHECK(ack229.faults.empty());
        CHECK(ack230.acked);        // edge 231
        CHECK(ack230.faults.empty());
        CHECK(late_ack229.acked);
        CHECK(one_mismatch(late_ack229.faults, 230));
    });
    add_case("RST-01 at LT: a reset of the whole chip at any point of a transaction between its own "
             "two I2C blocks, in a READ too, ends it on both lines at once: the slave sees nothing more "
             "of it, takes the address after the next START, and nothing is reported", [&] {
        unsigned wrong = 0, in_read = 0, in_last_read = 0;
        for (const auto& w : warm) {
            if (w->cut_in == READ) ++in_read;
            if (w->cut_in == (READ | NACK)) ++in_last_read;
            if (!w->right() && ++wrong <= 3)
                std::fprintf(stderr, "  reset in cycle %u, command 0x%02X: cut %d, quiet %d, finished %d, "
                             "NACK %d, bytes 0x%02X 0x%02X, faults %u\n", unsigned(w->reset),
                             unsigned(w->cut_in), w->cut, w->quiet, w->finished, w->nacked,
                             unsigned(w->got0), unsigned(w->got1), unsigned(w->faults.count()));
        }
        CHECK_EQ(wrong, 0u);
        CHECK_EQ(warm.size(), 596u);
        CHECK_EQ(in_read, 109u); // 108 clocks of BUSY, and the one before it shows
        CHECK_EQ(in_last_read, 109u);
    });
    add_case("RST-01: when only the master is reset, both lines go high at its reset edge, at LT in the "
             "middle of a byte and at UT between commands; the slave keeps its state, the dropped ACK "
             "is not checked, and the next START and address are taken", [&] {
        CHECK(alone.told_ack); // answered at the start, never used
        CHECK(alone.let_go.scl3 && alone.let_go.sda3 && !alone.let_go.sda_oe);
        CHECK_EQ(alone.before_restart.starts, 1u);
        // At 42 SCL is high and SDA low: SDA then rises, and that is a STOP on the wires.
        CHECK_EQ(alone.at44.stops, 0u);
        CHECK_EQ(alone.at45.stops, 1u);
        CHECK_EQ(alone.before_restart.stops, 1u);
        CHECK_EQ(alone.before_restart.address_matches, 0u);
        CHECK(alone.at122.scl2); // the new START finds SCL high and leaves it there
        CHECK(alone.acked);
        CHECK_EQ(alone.at_end.starts, 2u);
        CHECK_EQ(alone.at_end.stops, 1u);
        CHECK_EQ(alone.at_end.address_matches, 1u);
        CHECK(alone.faults.empty());
        CHECK(!alone_ut.held.scl3 && !alone_ut.held.sda3);
        CHECK(alone_ut.let_go.scl3 && alone_ut.let_go.sda3);
        CHECK_EQ(alone_ut.status, ADDRESSED);
        CHECK_EQ(alone_ut.after_stop.starts - alone_ut.before_stop.starts, 1u);
        CHECK_EQ(alone_ut.after_stop.stops - alone_ut.before_stop.stops, 1u);
        CHECK(alone_ut.faults.empty());
    });
    add_case("I2CM-07, I2CS-09 at LT: at PRESC 0, 1, 2 and 5 the slave acts on the edges of the master's "
             "quarter protocol: 3 clocks after quarter 2 starts, which waits 2, 1 or no clocks in "
             "each bit that raises SCL, and not at all in a START from an idle bus. At PRESC 0 its ACK "
             "reaches the master one clock too late", [&] {
        using v = std::vector<std::uint64_t>;
        // START or STOP: 2 quarters, the wait, 3. The address: 7 bits, 3 quarters, the wait, 3.
        CHECK(edges0.acted == (v{5, 50, 7, 7, 5}));
        CHECK(edges1.acted == (v{7, 73, 8, 8, 7}));
        CHECK(edges2.acted == (v{9, 96, 9, 9, 9}));
        CHECK(edges5.acted == (v{15, 189, 15, 15, 15}));
        for (const auto* e : {&edges0, &edges1, &edges2, &edges5}) CHECK(e->faults.empty());
        // The slave pulls SDA low 3 clocks after SCL falls; the master needs it 2 clocks (its
        // synchroniser) before quarter 2 of the ACK bit, which starts 3Q + the wait later.
        CHECK(edges0.nack);
        CHECK(!edges1.nack);
        CHECK(!edges2.nack);
        CHECK(!edges5.nack);
    });
    add_case("I2CM-07, TOP-03 at LT: with PRESC = 1 the slave follows the master's quarter-1 wait in "
             "each bit that has one, and its absence in the START from reset, so it acts on the right "
             "edges and the ACK is in time", [&] {
        CHECK_EQ(waits.starts10, 0u);
        CHECK_EQ(waits.starts11, 1u);
        CHECK_EQ(waits.status86, 0u);
        CHECK_EQ(waits.status87, ADDRESSED);
        CHECK_EQ(waits.mstatus96, BUS_ACTIVE);
        CHECK(waits.faults.empty());
    });
    add_case("LT: a command on another clock, or off a clock edge, is a model fault (bus-timing)", [&] {
        CHECK_EQ(misfit.clock_faults.count(), 1u);
        CHECK(misfit.clock_faults.first() && misfit.clock_faults.first()->code == "bus-timing");
        CHECK_EQ(misfit.edge_faults.count(), 1u);
        CHECK(misfit.edge_faults.first() && misfit.edge_faults.first()->code == "bus-timing");
        CHECK_EQ(misfit.release_faults.count(), 1u);
        CHECK(misfit.release_faults.first() && misfit.release_faults.first()->code == "bus-timing");
        CHECK_EQ(misfit.other_clock->functional_core().counted().starts, 0u);
    });
    add_case("Contract 3 cross-rung equivalence: the same script gives the same statuses, bytes and "
             "slave registers at UT as at LT; UT-I2C-SLAVE-IN-CALL and the read-pointer label are "
             "declared", [&] {
        CHECK_EQ(ut.mstatus_first, BUS_ACTIVE);
        CHECK_EQ(ut.status_first, ADDRESSED);
        CHECK_EQ(ut.status_stop, 0u);
        CHECK(ut.out.status == want_status);
        CHECK(ut.out.rx == want_rx);
        CHECK(ut.out.slave == want_slave);
        CHECK(has(stats_of(*bad.b), "\"deviations\":[\"PROVISIONAL-I2C-SLAVE-READ-POINTER\"]"));
        CHECK(fired(*ut.i2cs, "PROVISIONAL-I2C-SLAVE-READ-POINTER"));
        CHECK(!fired(*ut.i2cs, "PROVISIONAL-I2C-SLAVE-EDGES"));
        CHECK(fired(*ut.i2cs, "UT-I2C-SLAVE-IN-CALL"));
        CHECK(ut.faults.empty());
        CHECK(has(stats_of(*ut.i2cs), "\"rung\":\"ut\""));
        CHECK(has(stats_of(*ut.i2cs), "\"bytes_written\":2,\"bytes_sent\":2"));
    });
    add_case("Parameters: an unsupported value of each slave parameter is refused at end of "
             "elaboration, with its reason; the defaults are accepted", [&] {
        CHECK(only_refusal(*bad.a, "clock_stretch"));
        CHECK(only_refusal(*bad.b, "synchronizer_stages"));
        CHECK(only_refusal(*bad.c, "address_reset"));
        CHECK(only_refusal(*bad.d, "external_write_wins"));
        CHECK(lt.i2cs->refusals().empty());
        CHECK(ut.i2cs->refusals().empty());
    });
    return kalam::test::run_all(argc > 1 ? argv[1] : "");
}
