// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2c_regs_test.cpp
// Created     : 2026-11-27
// Description : I2C register test device tests on the I2C master's bus.
// =============================================================================
// I2C register test device on the I2C master's bus, at UT and at LT, beside a second device at
// another address: register writes and reads with the specified external-master protocol, burst
// access with the pointer wrapping 15 -> 0, the pointer byte taken mod 16, traffic to another
// address ignored, an absent address not acknowledged, and the device's clock stretch lengthening
// each byte it acknowledges, at LT only (I2CM-07). Expected values are typed by hand from Spec v1.2.1
// section 9 (I2C master table, I2CM-01 to I2CM-08; the I2C slave's external master protocol, I2CS-01,
// I2CS-05) and ADR section 9 (an I2C register device with 16 registers).
#include "../../ip/common/bus.hpp"
#include "../../ip/common/check.hpp"
#include "../../ip/common/manifest_identity.hpp"

#include <kalam/devices/i2c_regs.hpp>
#include <kalam/ip/i2cm/i2cm_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <sstream>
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
constexpr std::uint32_t BUSY = 1u << 0, ACK_ERR = 1u << 1;
constexpr std::uint8_t A = 0x50, B = 0x42, ABSENT = 0x10;

// Firmware for the I2C master: one access per cycle at LT, waiting for BUSY to fall.
struct firmware {
    initiator& cpu;
    bool lt;
    void tick() { if (lt) wait(T); }
    void w(std::uint32_t off, std::uint32_t v) { cpu.write(off, v); tick(); }
    std::uint32_t r(std::uint32_t off) {
        const std::uint32_t v = cpu.read(off);
        tick();
        return v;
    }
    void cmd(std::uint32_t v) {
        w(CMD, v);
        if (lt)
            while (r(STATUS) & BUSY) {}
    }
    bool send(std::uint8_t b) {
        w(TXDATA, b);
        cmd(WRITE);
        return !(r(STATUS) & ACK_ERR);
    }
    std::uint8_t receive(bool last) {
        cmd(last ? READ | NACK : READ);
        return std::uint8_t(r(RXDATA));
    }
    // START, {addr, W}, pointer, data ..., STOP. Stops sending at the first NACK.
    bool write_regs(std::uint8_t addr, std::uint8_t pointer, std::vector<std::uint8_t> data) {
        cmd(START);
        bool ok = send(std::uint8_t(addr << 1)) && send(pointer);
        for (auto d : data) ok = ok && send(d);
        cmd(STOP);
        return ok;
    }
    // START, {addr, W}, pointer, repeated START, {addr, R}, data ..., NACK, STOP.
    std::vector<std::uint8_t> read_regs(std::uint8_t addr, std::uint8_t pointer, unsigned n) {
        std::vector<std::uint8_t> v;
        cmd(START);
        if (send(std::uint8_t(addr << 1)) && send(pointer)) {
            cmd(START);
            if (send(std::uint8_t(addr << 1 | 1)))
                for (unsigned i = 0; i < n; ++i) v.push_back(receive(i + 1 == n));
        }
        cmd(STOP);
        return v;
    }
};

struct result {
    std::vector<bool> acked;
    std::vector<std::vector<std::uint8_t>> reads;
    std::uint32_t final_status = 99;
};

void script(initiator& cpu, result& out, bool lt) {
    firmware f{cpu, lt};
    f.w(PRESC, 0);
    f.w(CTRL, EN);
    out.acked.push_back(f.write_regs(A, 3, {0x5A}));
    out.acked.push_back(f.write_regs(A, 14, {0x11, 0x22, 0x33})); // 14, 15, then 0
    out.acked.push_back(f.write_regs(B, 0x13, {0x77}));           // pointer 0x13 mod 16 = 3
    out.reads.push_back(f.read_regs(A, 3, 1));
    out.reads.push_back(f.read_regs(A, 14, 3));
    out.acked.push_back(f.write_regs(ABSENT, 0, {0x99}));
    out.final_status = f.r(STATUS);
    out.reads.push_back(f.read_regs(B, 3, 1));
}

struct bench final : sc_module {
    scripted_control frame{RST, no_cycle - 1};
    sticky_fault_sink faults;
    kalam::devices::i2c_regs lt_a{"lt_a", A, sc_time(200, SC_NS)}, lt_b{"lt_b", B};
    kalam::devices::i2c_regs ut_a{"ut_a", A, sc_time(200, SC_NS)}, ut_b{"ut_b", B};
    std::unique_ptr<M::lt> lt_i2cm;
    std::unique_ptr<M::ut> ut_i2cm;
    initiator lt_cpu{"lt_cpu"}, ut_cpu{"ut_cpu"};
    result lt_out, ut_out;
    explicit bench(sc_module_name n) : sc_module(n) {
        frame.set_from(1, RUN);
        lt_i2cm = std::make_unique<M::lt>("lt_i2cm", D::soc_i2cm0, manifest_identity(), frame,
                                          faults, T);
        ut_i2cm = std::make_unique<M::ut>("ut_i2cm", D::soc_i2cm0, manifest_identity(), faults);
        lt_i2cm->bus(lt_a.i2c);
        lt_i2cm->bus(lt_b.i2c);
        ut_i2cm->bus(ut_a.i2c);
        ut_i2cm->bus(ut_b.i2c);
        lt_cpu.socket.bind(lt_i2cm->socket);
        ut_cpu.socket.bind(ut_i2cm->socket);
        SC_THREAD(lt_run);
        SC_THREAD(ut_run);
    }
    void lt_run() {
        wait_until(T);
        script(lt_cpu, lt_out, true);
    }
    void ut_run() {
        ut_i2cm->reset();
        script(ut_cpu, ut_out, false);
    }
};

// The master is reset in the middle of a data byte (LT) or between two commands (UT), with the bus held;
// new firmware then reads the register back. The devices are not reset.
struct reset_bench final : sc_module {
    scripted_control frame{RST, no_cycle - 1};
    sticky_fault_sink faults;
    kalam::devices::i2c_regs lt_a{"lt_a", A}, ut_a{"ut_a", A};
    std::unique_ptr<M::lt> lt_i2cm;
    std::unique_ptr<M::ut> ut_i2cm;
    initiator lt_cpu{"lt_cpu"}, ut_cpu{"ut_cpu"};
    std::vector<unsigned> lt_kept, ut_kept; // the register, and the registers written, after the reset
    std::vector<std::uint8_t> lt_read, ut_read;
    explicit reset_bench(sc_module_name n) : sc_module(n) {
        frame.set_from(1, RUN);
        frame.set_from(200, RST);
        frame.set_from(203, RUN);
        lt_i2cm = std::make_unique<M::lt>("lt_i2cm", D::soc_i2cm0, manifest_identity(), frame,
                                          faults, T);
        ut_i2cm = std::make_unique<M::ut>("ut_i2cm", D::soc_i2cm0, manifest_identity(), faults);
        lt_i2cm->bus(lt_a.i2c);
        ut_i2cm->bus(ut_a.i2c);
        lt_cpu.socket.bind(lt_i2cm->socket);
        ut_cpu.socket.bind(ut_i2cm->socket);
        SC_THREAD(lt_run);
        SC_THREAD(ut_run);
    }
    // START, {A, W}, pointer 3, 0x5A: the last byte is left running.
    static void cut_short(firmware& f) {
        f.w(PRESC, 0);
        f.w(CTRL, EN);
        f.cmd(START);
        CHECK(f.send(std::uint8_t(A << 1)) && f.send(3));
        f.w(TXDATA, 0x5A);
        f.w(CMD, WRITE);
    }
    static void keep(const kalam::devices::i2c_regs& d, std::vector<unsigned>& out) {
        out = {d.reg(3), unsigned(d.register_writes())};
    }
    void lt_run() {
        wait_until(T * 50.0);
        firmware f{lt_cpu, true};
        cut_short(f);
        CHECK(sc_time_stamp() < T * 200.0); // the reset comes inside the byte, 54 clocks long
        CHECK(sc_time_stamp() > T * 150.0);
        wait_until(T * 210.0);
        keep(lt_a, lt_kept);
        f.w(PRESC, 0);
        f.w(CTRL, EN);
        lt_read = f.read_regs(A, 3, 1);
    }
    void ut_run() {
        ut_i2cm->reset();
        firmware f{ut_cpu, false};
        cut_short(f);
        ut_i2cm->reset();
        keep(ut_a, ut_kept);
        f.w(CTRL, EN);
        ut_read = f.read_regs(A, 3, 1);
    }
};

bool has(const std::string& s, const std::string& want) {
    if (s.find(want) != std::string::npos) return true;
    std::fprintf(stderr, "  missing %s in %s\n", want.c_str(), s.c_str());
    return false;
}

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam device test broker"));
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    // An error is shown and counted, not thrown: this script expects none, and a throw inside an
    // access would unwind past the initiator's attached status extension.
    sc_report_handler::set_actions(SC_ERROR, SC_DISPLAY);
    bench b("b");
    reset_bench r("r");
    sc_start(T * 20000.0);

    add_case("I2CS-01, I2CS-05, ADR 9: the 16-register device takes writes and serves reads with "
             "the external-master protocol, wraps its pointer 15 -> 0 and uses the pointer byte "
             "mod 16; the device at the other address ignores the traffic; an absent address is "
             "not acknowledged; UT and LT agree", [&] {
        using bytes = std::vector<std::uint8_t>;
        for (const result* r : {&b.lt_out, &b.ut_out}) {
            CHECK(r->acked == (std::vector<bool>{true, true, true, false}));
            CHECK_EQ(r->reads.size(), 3u);
            if (r->reads.size() == 3) {
                CHECK(r->reads[0] == (bytes{0x5A}));
                CHECK(r->reads[1] == (bytes{0x11, 0x22, 0x33}));
                CHECK(r->reads[2] == (bytes{0x77}));
            }
            CHECK_EQ(r->final_status, ACK_ERR);
        }
        for (const auto* a : {&b.lt_a, &b.ut_a}) {
            CHECK_EQ(a->reg(3), 0x5Au);
            CHECK_EQ(a->reg(14), 0x11u);
            CHECK_EQ(a->reg(15), 0x22u);
            CHECK_EQ(a->reg(0), 0x33u);
            CHECK_EQ(a->register_writes(), 4u);
            CHECK_EQ(a->register_reads(), 4u);
        }
        for (const auto* d : {&b.lt_b, &b.ut_b}) {
            CHECK_EQ(d->reg(3), 0x77u);
            CHECK_EQ(d->register_writes(), 1u);
            CHECK_EQ(d->register_reads(), 1u);
            for (unsigned i = 0; i < 16; ++i)
                if (i != 3) CHECK_EQ(d->reg(i), 0u);
        }
        CHECK(b.faults.empty());
        CHECK_EQ(sc_report_handler::get_count(SC_ERROR), 0);
    });
    add_case("I2CM-02, I2CM-07: at LT, with PRESC = 0, the device's 200 ns hold of SCL in the ACK bit "
             "adds 20 clocks to each of the 14 bytes it acknowledges, in place of the bit's own "
             "wait; it does not stretch a byte it sends; UT has no clock, so n/a (UT)", [&] {
        std::ostringstream lt, ut;
        b.lt_i2cm->write_stats(lt);
        b.ut_i2cm->write_stats(ut);
        CHECK(has(lt.str(), "\"stretch_cycles\":280,"));
        CHECK(has(ut.str(), "\"stretch_cycles\":\"n/a (UT)\","));
    });
    add_case("RST-01, LT-I2C-BYTE-REPLY: a reset of the master lets go of the lines and does not reset the "
             "device: a byte it has taken stays taken, and the next START finds it ready", [&] {
        const std::vector<unsigned> kept{0x5A, 1};
        CHECK(r.lt_kept == kept);
        CHECK(r.ut_kept == kept);
        CHECK(r.lt_read == std::vector<std::uint8_t>{0x5A});
        CHECK(r.ut_read == std::vector<std::uint8_t>{0x5A});
        std::ostringstream lt;
        r.lt_i2cm->write_stats(lt);
        CHECK(has(lt.str(), "\"aborted_by_reset\":1,"));
        CHECK(r.faults.empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
