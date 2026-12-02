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
// lands on the clock edge the reference RTL acts on (provisional); a READ
// started before the slave captured its byte is declared, and a core write that changes that byte
// is reported; UT and LT give the same function; the parameters refuse unsupported values.
// Expected values are typed by hand from Spec v1.2 (section 9 I2C master and slave tables,
// I2CM-01 to I2CM-07, I2CS-01 to I2CS-08, TOP-02, TOP-03), I2CM-07 as the reference RTL's
// description states it (kit v1.2.2, rtl_ref/p3_i2cm/spec.md), and Kalam IP contract 3 (C5, C8,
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
constexpr std::uint32_t REG0 = 0x00, REG2 = 0x08, REG3 = 0x0C, REG5 = 0x14, REG6 = 0x18,
                        STATUS = 0x24;
constexpr std::uint32_t MW = 1u << 0, ADDRESSED = 1u << 1;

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
    std::uint8_t got = 0xAA; // the READ's answer
    std::string at_once;     // statistics right after the `ahead` read
    late_lt(sc_module_name n, finish f) : sc_module(n), how(f) {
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

// ---- LT: PRESC = 1, where quarter 1 of every bit waits 1 clock (I2CM-07). -------------------

struct wait_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> i2cm;
    std::unique_ptr<S::lt> i2cs;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    std::uint32_t mstatus96 = 99, status86 = 99, status87 = 99;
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
        mcpu.write(CMD, START); // cycle 3: edges 4 to 13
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
        wait_until(at_edge(86));
        status86 = scpu.read(STATUS);
        wait(T);
        status87 = scpu.read(STATUS);
    }
};

// ---- LT: calls that do not fit the slave's clock are model faults. --------------------------

struct misfit_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink clock_faults, edge_faults;
    std::unique_ptr<S::lt> other_clock, off_edge;
    driver a{"a"}, b{"b"};
    explicit misfit_lt(sc_module_name n) : sc_module(n) {
        other_clock = std::make_unique<S::lt>("i2cs0", D::soc_i2cs0, manifest_identity(), frame,
                                              clock_faults, T);
        off_edge = std::make_unique<S::lt>("i2cs1", D::soc_i2cs0, manifest_identity(), frame,
                                           edge_faults, T);
        a.bus.bind(other_clock->i2c);
        b.bus.bind(off_edge->i2c);
        SC_THREAD(run);
    }
    void run() {
        wait_until(at_edge(5));
        a.bus->start(SC_ZERO_TIME, M::bus_timing{T * 2.0, 3, 0, 2});
        b.bus->start(T / 2.0, M::bus_timing{T, 3, 0, 2});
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
    pair_ut ut("ut");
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

    add_case("I2CS-01 to I2CS-05, I2CS-08, TOP-03 at LT: the slave answers the master's commands; "
             "ADDRESSED rises on the edge the reference RTL acts on the address byte's last SCL "
             "fall (provisional)", [&] {
        CHECK_EQ(lt.status114, 0u);
        CHECK_EQ(lt.status115, ADDRESSED);
        CHECK_EQ(lt.mstatus128, BUS_ACTIVE); // the ACK: no ACK_ERR
        CHECK(lt.out.status == want_status);
        CHECK(lt.out.rx == want_rx);
        CHECK(lt.out.slave == want_slave);
        CHECK(fired(*lt.i2cs, "PROVISIONAL-I2C-SLAVE-EDGES"));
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
             "declared; a core write that changes the byte is reported, not passed silently", [&] {
        CHECK(fired(*late.i2cs, "LT-I2C-SLAVE-LATE-LOAD"));
        // A legal bus: the slave changes SDA only while SCL is low, so it sees no condition of its own.
        CHECK(has(stats_of(*late.i2cs), "\"starts\":2,\"stops\":0,\"address_matches\":2,"));
        CHECK(has(stats_of(*late.i2cs), "\"bytes_written\":0,\"bytes_sent\":1,"));
        CHECK(has(stats_of(*late.i2cs), "\"answer_mismatches\":1"));
        const auto& loads = late.i2cs->functional_core().loads();
        CHECK(!loads.empty() && loads.back().edge == 238u && loads.back().byte == 0xF0u);
        CHECK_EQ(unsigned(late.got), 0x0Fu);
        CHECK(late.faults.empty());
    });
    add_case("LT-I2C-SLAVE-LATE-LOAD at the platform's final settle: with no slave access or bus "
             "call after the capture, the settle reports and counts the changed byte", [&] {
        CHECK_EQ(unsigned(late_settle.got), 0x0Fu);
        const auto& loads = late_settle.i2cs->functional_core().loads();
        CHECK(!loads.empty() && loads.back().edge == 238u && loads.back().byte == 0xF0u);
        CHECK(has(stats_of(*late_settle.i2cs), "\"answer_mismatches\":1"));
        // The error, once from each late bench.
        CHECK_EQ(sc_report_handler::get_count("kalam/ip/i2c_slave/answer-mismatch"), 3);
        CHECK(late_settle.faults.empty());
    });
    add_case("LT-I2C-SLAVE-LATE-LOAD ahead of simulated time: an access whose cycle lies past the "
             "capture edge reports and counts the changed byte before it returns", [&] {
        CHECK_EQ(unsigned(late_ahead.got), 0x0Fu);
        CHECK(has(late_ahead.at_once, "\"answer_mismatches\":1"));
        CHECK(late_ahead.faults.empty());
    });
    add_case("I2CM-07, TOP-03 at LT: with PRESC = 1 the slave follows the master's quarter-1 wait in "
             "every bit, so ADDRESSED still rises on the RTL's edge and the ACK is in time", [&] {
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
        CHECK_EQ(misfit.other_clock->functional_core().counted().starts, 0u);
    });
    add_case("Contract 3 cross-rung equivalence: the same script gives the same statuses, bytes and "
             "slave registers at UT as at LT; UT-I2C-SLAVE-IN-CALL is declared", [&] {
        CHECK_EQ(ut.mstatus_first, BUS_ACTIVE);
        CHECK_EQ(ut.status_first, ADDRESSED);
        CHECK_EQ(ut.status_stop, 0u);
        CHECK(ut.out.status == want_status);
        CHECK(ut.out.rx == want_rx);
        CHECK(ut.out.slave == want_slave);
        CHECK(fired(*ut.i2cs, "PROVISIONAL-I2C-SLAVE-EDGES"));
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
