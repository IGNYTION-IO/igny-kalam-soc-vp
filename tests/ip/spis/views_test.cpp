// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views_test.cpp
// Created     : 2026-12-01
// Description : SPI slave UT and LT view tests.
// =============================================================================
// SPI slave UT and LT views on the SPI master's transaction-level bus: 64 bytes written by the SPI
// master into the mailbox read back unchanged in each of the 4 modes; a program loaded through the
// boot port into the instruction memory reads back byte for byte, with illegal commands and short
// transactions having no effect; at LT each word reaches the boot port on the edge that acts on its
// last sampling SCLK edge (SPIS-09); a reset known when a byte starts ends the byte's reply on its edge,
// and one that is not, like a deselect or a core write that changes the reply, is a fault; a
// mailbox register above 15 and a transaction longer than 65,535 bytes are faults and write
// nothing; calls that do not fit the slave's clock, a clock faster than clk / 8 and an unbound boot
// port are faults; UT and LT give the same function; the parameters refuse unsupported
// values. Expected values are typed by hand from Spec v1.2.1 (section 6 boot sequence and command
// set, BOOT-01 to BOOT-05, MEM-02; section 8 SPI master and slave tables, SPIM-01 to SPIM-07,
// SPIS-01 to SPIS-07, SPIS-09; TOP-03) and Kalam IP contract 3 (C5, C8, C9).
#include "../common/bus.hpp"
#include "../common/check.hpp"
#include "../common/manifest_identity.hpp"

#include <kalam/ip/memory/memory_views.hpp>
#include <kalam/ip/spim/spim_views.hpp>
#include <kalam/ip/spis/spis_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <sstream>
#include <utility>
#include <vector>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace M = kalam::ip::spim;
namespace S = kalam::ip::spis;
namespace MEM = kalam::ip::memory;
namespace D = kalam::regs::generated;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false}, HOLD{true, true, false};
// SPI master registers and bits.
constexpr std::uint32_t CTRL = 0x00, TXDATA = 0x08, RXDATA = 0x0C, MSTATUS = 0x10;
constexpr std::uint32_t EN = 1u << 0, CS_ASSERT = 1u << 4;
constexpr std::uint32_t BUSY = 1u << 0;
// SPI slave registers and bits.
constexpr std::uint32_t MBOX0 = 0x00, CFG = 0x40, STATUS = 0x44;
constexpr std::uint32_t HW = 1u << 0, SELECTED = 1u << 1;

using bytes_t = std::vector<std::uint8_t>;

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }
std::uint64_t now_cycle() { return std::uint64_t(sc_time_stamp() / T); }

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

using ids_t = std::vector<std::string>;

bool fired(const view_base& v, const std::string& id) {
    for (const auto& d : v.deviations())
        if (d == id) return true;
    return false;
}

std::uint32_t le(const bytes_t& b, std::size_t at) {
    return std::uint32_t(b[at]) | std::uint32_t(b[at + 1]) << 8 | std::uint32_t(b[at + 2]) << 16 |
           std::uint32_t(b[at + 3]) << 24;
}

// Debug transport: the boot port's path into the instruction memory.
unsigned dbg(initiator& i, tlm::tlm_command cmd, std::uint32_t off, std::uint32_t& v) {
    tlm::tlm_generic_payload gp;
    unsigned char data[4];
    for (unsigned k = 0; k < 4; ++k) data[k] = (v >> (8 * k)) & 0xff;
    gp.set_command(cmd);
    gp.set_address(off);
    gp.set_data_ptr(data);
    gp.set_data_length(4);
    gp.set_streaming_width(4);
    const unsigned n = i.socket->transport_dbg(gp);
    if (cmd == tlm::TLM_READ_COMMAND) {
        v = 0;
        for (unsigned k = 0; k < 4; ++k) v |= std::uint32_t(data[k]) << (8 * k);
    }
    return n;
}

// A test platform's boot port: words go to the instruction memory's boot backdoor (debug
// transport, open only while boot_hold is applied), with the time each arrived for.
struct boot_adapter final : sc_module, S::boot_port_if {
    initiator mem{"mem"};
    struct arrival {
        sc_time at;
        std::uint8_t index;
        std::uint32_t word;
    };
    std::vector<arrival> writes;
    explicit boot_adapter(sc_module_name n) : sc_module(n) {}
    bool write_word(std::uint8_t index, std::uint32_t word, const sc_time& delay) override {
        writes.push_back({sc_time_stamp() + delay, index, word});
        std::uint32_t v = word;
        return dbg(mem, tlm::TLM_WRITE_COMMAND, 4u * index, v) == 4;
    }
    bool read_word(std::uint8_t index, std::uint32_t& word) const override {
        return dbg(const_cast<initiator&>(mem), tlm::TLM_READ_COMMAND, 4u * index, word) == 4;
    }
};

// The SPI master as a host, driven by its CPU. `poll`: wait for each transfer to end (LT); at UT
// it ends within its store. `starts` holds the cycle of each TXDATA store (LT): its transfer
// starts on the next edge.
struct host {
    initiator& cpu;
    bool poll;
    std::uint32_t mode = 0;
    std::vector<std::uint64_t> starts;
    host(initiator& c, bool p) : cpu(c), poll(p) {}
    void pause() {
        if (poll) wait(T);
    }
    void ctrl(std::uint32_t v) {
        cpu.write(CTRL, v);
        pause();
    }
    void select() { ctrl(EN | (mode << 1) | CS_ASSERT); }
    void deselect() { ctrl(EN | (mode << 1)); }
    std::uint8_t xfer(std::uint8_t b) {
        if (poll) starts.push_back(now_cycle());
        cpu.write(TXDATA, b);
        if (poll) {
            wait(T);
            while (cpu.read(MSTATUS) & BUSY) wait(T);
            wait(T);
        }
        const auto r = std::uint8_t(cpu.read(RXDATA));
        pause();
        return r;
    }
    bytes_t txn(const bytes_t& out) {
        select();
        bytes_t in;
        for (const auto b : out) in.push_back(xfer(b));
        deselect();
        return in;
    }
};

// ---- SPIS-04: 64 bytes into the mailbox and back, in each mode. -------------------------------

std::uint8_t pattern(std::uint32_t mode, unsigned i) {
    return std::uint8_t(0x5Au ^ ((mode * 64u + i) * 37u));
}

struct s2s_result {
    std::vector<bytes_t> id, wrote, read;     // per mode: MISO in READ_ID, WRITE_MBOX, READ_MBOX
    std::vector<std::vector<std::uint32_t>> mbox; // MBOX0 to MBOX15 after each mode's write
    std::vector<std::uint32_t> selected, status; // STATUS mid-READ_ID; after the write
};

// The modes in the order the script runs them. Each CPOL change then comes at a select into a mode
// in which a misplaced idle-level change would be a sample (0 to 2 is harmless, 2 to 1 and 1 to 3
// are not), so placing the level at the select is tested.
constexpr std::uint32_t mode_order[4] = {0, 2, 1, 3};

void s2s_script(host& h, initiator& scpu, s2s_result& out) {
    for (const std::uint32_t mode : mode_order) {
        scpu.write(CFG, mode); // applied at the next select (SPIS-05)
        h.pause();
        h.mode = mode;
        h.select();
        bytes_t id{h.xfer(0x9F)};
        out.selected.push_back(scpu.read(STATUS));
        h.pause();
        for (int i = 0; i < 5; ++i) id.push_back(h.xfer(0));
        h.deselect();
        out.id.push_back(id);
        bytes_t w{0x10, 0x00};
        for (unsigned i = 0; i < 64; ++i) w.push_back(pattern(mode, i));
        out.wrote.push_back(h.txn(w));
        std::vector<std::uint32_t> mb;
        for (std::uint32_t k = 0; k < 16; ++k) {
            mb.push_back(scpu.read(MBOX0 + 4 * k));
            h.pause();
        }
        out.mbox.push_back(mb);
        out.status.push_back(scpu.read(STATUS));
        h.pause();
        scpu.write(STATUS, HW); // write 1 to clear
        h.pause();
        bytes_t r{0x11, 0x00, 0x00};
        r.resize(3 + 64, 0);
        out.read.push_back(h.txn(r));
    }
}

struct s2s_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> spim;
    std::unique_ptr<S::lt> spis;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    host h{mcpu, true};
    s2s_result out;
    std::uint32_t final_status = 99;
    explicit s2s_lt(sc_module_name n) : sc_module(n) {
        spim = std::make_unique<M::lt>("spim0", D::soc_spim0, manifest_identity(), frame, faults, T);
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults, T);
        spim->cs0(spis->spi);
        mcpu.socket.bind(spim->socket);
        scpu.socket.bind(spis->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1)); // CLKDIV resets to 3: a half period is 4 clocks, clk / 8
        s2s_script(h, scpu, out);
        wait(T * 4.0);
        final_status = scpu.read(STATUS); // deselected; HOST_WROTE cleared before the read
    }
};

struct s2s_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<M::ut> spim;
    std::unique_ptr<S::ut> spis;
    initiator mcpu{"mcpu"}, scpu{"scpu"};
    host h{mcpu, false};
    s2s_result out;
    explicit s2s_ut(sc_module_name n) : sc_module(n) {
        spim = std::make_unique<M::ut>("spim0", D::soc_spim0, manifest_identity(), faults);
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        spim->cs0(spis->spi);
        mcpu.socket.bind(spim->socket);
        scpu.socket.bind(spis->socket);
        SC_THREAD(script);
    }
    void script() {
        spim->reset();
        spis->reset();
        s2s_script(h, scpu, out);
    }
};

// ---- Section 6, BOOT-01 to BOOT-05, MEM-02: a program through the boot port. -----------------

std::uint8_t program(unsigned i) { return std::uint8_t(0x13u + i * 29u); }

struct boot_result {
    bytes_t wrote, illegal, cut, read, read_cut;
    std::vector<std::uint32_t> imem; // words 0x10 to 0x17, 0x20, 0x21 and 0x55 afterwards
};

void boot_script(host& h, const boot_adapter& port, boot_result& out) {
    h.mode = 0;
    bytes_t w{0x02, 0x10}; // 8 words from index 0x10
    for (unsigned i = 0; i < 32; ++i) w.push_back(program(i));
    out.wrote = h.txn(w);
    out.illegal = h.txn({0x55, 0x55, 1, 2, 3, 4, 5, 6}); // BOOT-01: no effect
    out.cut = h.txn({0x02, 0x20, 0xA0, 0xA1, 0xA2, 0xA3, 0xB0, 0xB1}); // BOOT-02: 0x21 cut short
    bytes_t r{0x03, 0x10, 0x00};
    r.resize(3 + 32, 0);
    out.read = h.txn(r);
    out.read_cut = h.txn({0x03, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    for (unsigned k : {0x10u, 0x11u, 0x12u, 0x13u, 0x14u, 0x15u, 0x16u, 0x17u, 0x20u, 0x21u, 0x55u}) {
        std::uint32_t v = 0xFFFFFFFF;
        CHECK(port.read_word(std::uint8_t(k), v));
        out.imem.push_back(v);
    }
}

struct boot_lt final : sc_module {
    scripted_control host_frame{make_frame({{1, RUN}})};
    scripted_control chip_frame{make_frame({{1, HOLD}})}; // held for the whole load
    sticky_fault_sink faults;
    std::unique_ptr<M::lt> spim;
    std::unique_ptr<S::lt> spis;
    std::unique_ptr<MEM::imem::lt> imem;
    boot_adapter port{"port"};
    initiator mcpu{"mcpu"};
    host h{mcpu, true};
    boot_result out;
    explicit boot_lt(sc_module_name n) : sc_module(n) {
        spim = std::make_unique<M::lt>("spim0", D::soc_spim0, manifest_identity(), host_frame,
                                       faults, T);
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), chip_frame,
                                       faults, T);
        imem = std::make_unique<MEM::imem::lt>("imem", manifest_identity(), chip_frame, faults, T,
                                               1024);
        spim->cs0(spis->spi);
        spis->boot(port);
        port.mem.socket.bind(imem->socket);
        mcpu.socket.bind(spim->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        boot_script(h, port, out);
    }
};

struct boot_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<M::ut> spim;
    std::unique_ptr<S::ut> spis;
    std::unique_ptr<MEM::imem::ut> imem;
    boot_adapter port{"port"};
    initiator mcpu{"mcpu"};
    host h{mcpu, false};
    boot_result out;
    explicit boot_ut(sc_module_name n) : sc_module(n) {
        spim = std::make_unique<M::ut>("spim0", D::soc_spim0, manifest_identity(), faults);
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        imem = std::make_unique<MEM::imem::ut>("imem", manifest_identity(), faults, 1024);
        spim->cs0(spis->spi);
        spis->boot(port);
        port.mem.socket.bind(imem->socket);
        mcpu.socket.bind(spim->socket);
        SC_THREAD(script);
    }
    void script() {
        spim->reset();
        spis->reset();
        imem->reset();
        spis->set_boot_hold(true);
        imem->set_boot_hold(true);
        boot_script(h, port, out);
    }
};

// ---- LT: a host other than the SPI master, which places bytes back to back. ------------------

struct driver final : sc_module {
    sc_port<M::spi_device_if> bus{"bus"};
    explicit driver(sc_module_name n) : sc_module(n) {}
    std::uint8_t byte(std::uint8_t mosi, bool cpol, bool cpha, std::uint32_t half,
                      const sc_time& clock = T, const sc_time& delay = SC_ZERO_TIME) {
        M::spi_frame f;
        f.mosi = mosi;
        f.cpol = cpol;
        f.cpha = cpha;
        f.half = half;
        f.clock = clock;
        f.duration = clock * (16.0 * half);
        return bus->transfer(f, delay);
    }
};

// Mode 1, half period 4: byte k starts on edge 10 + 64k. Its last sample is the 16th toggle
// (k's start + 64), acted on 3 edges later: the slave sets the next byte to send on edge
// 10 + 64k + 67, after the next byte has started.
// How the run ends. `access`: the host deselects at 280 and the core reads STATUS at 300.
// `settle`: the host stays selected and the run ends with the platform's settle at 300, not a slave
// access or bus call, so only the settle can report the changed byte. `ahead`: a STATUS read made at
// 204 for cycle 234 (temporal decoupling), which applies the first sample that differs (cycle 225)
// before simulated time reaches it, so only that access can report it at once (`at_once`).
enum class finish { access, settle, ahead };

struct late_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> spis;
    driver host_{"host"};
    initiator scpu{"scpu"};
    const finish how;
    bytes_t got;
    std::string at_once; // statistics right after the `ahead` read
    late_lt(sc_module_name n, finish f) : sc_module(n), how(f) {
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults, T);
        host_.bus.bind(spis->spi);
        scpu.socket.bind(spis->socket);
        SC_THREAD(run_host);
        SC_THREAD(core);
    }
    void run_host() {
        wait_until(at_edge(5));
        host_.bus->chip_select(true, SC_ZERO_TIME);
        const std::uint8_t out[] = {0x11, 0x00, 0x00, 0x00}; // READ_MBOX 0, dummy, data byte 0
        for (unsigned k = 0; k < 4; ++k) {
            wait_until(at_edge(10 + 64 * k));
            got.push_back(host_.byte(out[k], false, true, 4));
        }
        if (how == finish::settle) return;
        wait_until(at_edge(280));
        host_.bus->chip_select(false, SC_ZERO_TIME);
    }
    void core() {
        wait_until(at_edge(1));
        scpu.write(CFG, 1);
        wait(T);
        scpu.write(MBOX0, 0x11223344);
        // The dummy byte (from 138) ends on edge 205, which captures MBOX0 and sets its byte 0.
        // Data byte 0 started on 202 with byte 0x44; this store lands on edge 205 first.
        wait_until(at_edge(204));
        scpu.write(MBOX0, 0x99887766);
        if (how == finish::ahead) {
            scpu.read(STATUS, T * 30.0);
            at_once = stats_of(*spis);
            return;
        }
        wait_until(at_edge(300));
        if (how == finish::settle)
            spis->settle(sc_time_stamp());
        else
            scpu.read(STATUS);
    }
};

// A READ_ID whose first data byte (0x4B = 0100 1011) is disturbed after it starts. Times are from
// `base`: the host selects at 5 and starts the command, dummy and data bytes on 10, 78 and 146, so it
// samples the data bits in cycles 149, 157, 165, 173, 181, 189, 197 and 205. After the data byte the
// slave is not called again unless `more`: the run ends with the platform's settle at 400.
struct disturbed_lt final : sc_module {
    struct plan {
        std::uint64_t reset = 0;    // reset asserted from this cycle, for 3 cycles (0: none)
        bool known = true;          // published before the byte starts, or only at `reset`
        std::uint64_t deselect = 0; // spis_cs_n rises in this cycle (0: after the run)
        bool more = false;          // one more byte from 214
        std::uint64_t base = 0, power_on = 1; // the power-on reset lasts this many cycles
    };
    const plan how;
    scripted_control frame;
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> spis;
    driver host_{"host"};
    bytes_t got;
    disturbed_lt(sc_module_name n, const plan& p)
        : sc_module(n), how(p), frame(RST, p.known ? no_cycle - 1 : p.base + 146) {
        frame.set_from(p.power_on, RUN);
        if (p.reset && p.known) script_reset();
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults, T);
        host_.bus.bind(spis->spi);
        SC_THREAD(run_host);
        if (!p.known || p.deselect) SC_THREAD(disturb);
    }
    void script_reset() {
        frame.set_from(how.base + how.reset, RST);
        frame.set_from(how.base + how.reset + 3, RUN);
    }
    void run_host() {
        wait_until(at_edge(how.base + 5));
        host_.bus->chip_select(true, SC_ZERO_TIME);
        for (const auto& [at, mosi] : {std::pair<std::uint64_t, std::uint8_t>{10, 0x9F}, {78, 0x00},
                                       {146, 0x00}}) {
            wait_until(at_edge(how.base + at));
            got.push_back(host_.byte(mosi, false, false, 4));
        }
        if (how.more) {
            wait_until(at_edge(how.base + 214));
            got.push_back(host_.byte(0x00, false, false, 4));
        }
        wait_until(at_edge(how.base + 400));
        spis->settle();
    }
    void disturb() {
        wait_until(at_edge(how.base + 147)); // the data byte has been answered
        if (!how.known) {
            script_reset();
            frame.publish_through(no_cycle - 1);
        }
        if (how.deselect) host_.bus->chip_select(false, T * double(how.deselect - 147));
    }
};

// Host commands the Spec does not define, and the same core's next transactions: the same script at
// each rung.
struct undefined_result {
    std::vector<bytes_t> miso;
    std::vector<std::uint32_t> mbox; // MBOX0 and MBOX15 after the writes
    std::uint32_t status = 99;
};

struct undefined_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> spis;
    initiator scpu{"scpu"};
    driver host_{"host"};
    undefined_result out;
    explicit undefined_lt(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults, T);
        host_.bus.bind(spis->spi);
        scpu.socket.bind(spis->socket);
        SC_THREAD(run);
    }
    void run();
};

struct undefined_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<S::ut> spis;
    initiator scpu{"scpu"};
    driver host_{"host"};
    undefined_result out;
    explicit undefined_ut(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        host_.bus.bind(spis->spi);
        scpu.socket.bind(spis->socket);
        SC_THREAD(run);
    }
    void run();
};

// `lt`: clocks pass between the calls.
template <typename Bench> void undefined_script(Bench& b, bool lt) {
    auto pass = [lt](double clocks) {
        if (lt) wait(T * clocks);
    };
    const sc_time clock = lt ? T : SC_ZERO_TIME;
    auto txn = [&](const bytes_t& out) {
        b.host_.bus->chip_select(true, SC_ZERO_TIME);
        pass(5);
        bytes_t in;
        for (const auto mosi : out) {
            in.push_back(b.host_.byte(mosi, false, false, 4, clock));
            pass(68);
        }
        b.host_.bus->chip_select(false, SC_ZERO_TIME);
        pass(5);
        b.out.miso.push_back(in);
    };
    b.scpu.write(MBOX0, 0x12345678);
    pass(1);
    b.scpu.write(MBOX0 + 4 * 15, 0xFFFFFFFF);
    pass(1);
    txn({0x10, 0x10, 0xEF, 0xBE, 0xAD, 0xDE}); // WRITE_MBOX 16: mod 16 would be register 0
    txn({0x11, 0xFF, 0, 0, 0, 0, 0});          // READ_MBOX 255: mod 16 would be register 15
    b.out.mbox.push_back(b.scpu.read(MBOX0));
    pass(1);
    b.out.mbox.push_back(b.scpu.read(MBOX0 + 4 * 15));
    pass(1);
    b.out.status = b.scpu.read(STATUS);
    pass(1);
    txn({0x11, 0x00, 0, 0, 0, 0, 0}); // a defined command then works
}
void undefined_lt::run() {
    wait_until(at_edge(1));
    undefined_script(*this, true);
    spis->settle(); // the last byte's end and the deselect
}
void undefined_ut::run() {
    spis->reset();
    undefined_script(*this, false);
}

// One WRITE_MBOX transaction of `total` bytes at UT.
struct overlong_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<S::ut> spis;
    driver host_{"host"};
    std::uint64_t before = 99, words_before = 0, words_after = 0;
    explicit overlong_ut(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        host_.bus.bind(spis->spi);
        SC_THREAD(run);
    }
    void run() {
        spis->reset();
        host_.bus->chip_select(true, SC_ZERO_TIME);
        for (std::uint32_t k = 0; k < 65535; ++k)
            host_.byte(k == 0 ? 0x10 : 0x00, false, false, 4, SC_ZERO_TIME);
        before = faults.count();
        words_before = spis->functional_core().counted().mbox_words_written;
        for (std::uint32_t k = 0; k < 8; ++k) host_.byte(0xAA, false, false, 4, SC_ZERO_TIME);
        words_after = spis->functional_core().counted().mbox_words_written;
        host_.bus->chip_select(false, SC_ZERO_TIME);
    }
};

// Calls that do not fit: a clock faster than clk / 8, another clock, an edge between clocks, the
// SCLK idle level after the slave has run past the select, and a word with no boot port.
struct misfit_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    scripted_control held{make_frame({{1, HOLD}})};
    sticky_fault_sink fast_faults, clock_faults, level_faults, boot_faults;
    std::unique_ptr<S::lt> fast, other_clock, level, unbound;
    driver a{"a"}, b{"b"}, c{"c"}, d{"d"};
    initiator ccpu{"ccpu"};
    std::uint8_t fast_reply = 99;
    std::uint32_t level_status = 99, level_before = 99;
    explicit misfit_lt(sc_module_name n) : sc_module(n) {
        fast = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame,
                                       fast_faults, T);
        other_clock = std::make_unique<S::lt>("spis1", D::soc_spis0, manifest_identity(), frame,
                                              clock_faults, T);
        level = std::make_unique<S::lt>("spis2", D::soc_spis0, manifest_identity(), frame,
                                        level_faults, T);
        unbound = std::make_unique<S::lt>("spis3", D::soc_spis0, manifest_identity(), held,
                                          boot_faults, T);
        a.bus.bind(fast->spi);
        b.bus.bind(other_clock->spi);
        c.bus.bind(level->spi);
        d.bus.bind(unbound->spi);
        ccpu.socket.bind(level->socket);
        SC_THREAD(run);
        SC_THREAD(run_level);
        SC_THREAD(run_unbound);
    }
    void run() {
        wait_until(at_edge(5));
        a.bus->chip_select(true, SC_ZERO_TIME);
        b.bus->chip_select(true, SC_ZERO_TIME);
        wait_until(at_edge(10));
        fast_reply = a.byte(0x9F, false, false, 3); // clk / 6
        b.byte(0x9F, false, false, 4, T * 2.0);
        b.byte(0x9F, false, false, 4, T, T / 2.0);
        b.bus->chip_select(false, T / 2.0); // between clock edges
    }
    void run_level() {
        wait_until(at_edge(1));
        ccpu.write(CFG, 2); // mode 2: CPOL = 1
        wait_until(at_edge(3));
        level_before = ccpu.read(STATUS); // no host call yet: the view takes it as deselected
        wait_until(at_edge(5));
        c.bus->chip_select(true, SC_ZERO_TIME);
        wait_until(at_edge(20));
        level_status = ccpu.read(STATUS); // the slave has run past the select
        wait_until(at_edge(30));
        c.byte(0x9F, true, false, 4);
    }
    void run_unbound() {
        wait_until(at_edge(5));
        d.bus->chip_select(true, SC_ZERO_TIME);
        const std::uint8_t out[] = {0x02, 0x00, 1, 2, 3, 4}; // one word; completes on 393
        for (unsigned k = 0; k < 6; ++k) {
            wait_until(at_edge(10 + 64 * k));
            d.byte(out[k], false, false, 4);
        }
        wait_until(at_edge(400));
        d.bus->chip_select(false, SC_ZERO_TIME);
        // READ_IMEM 0 for one word: the dummy byte's last sample (621) captures word 0, and the
        // data byte's (877) word 1. Each capture has no memory to read; a prediction reports none.
        wait_until(at_edge(420));
        d.bus->chip_select(true, SC_ZERO_TIME);
        const std::uint8_t in[] = {0x03, 0x00, 0x00, 0, 0, 0, 0};
        for (unsigned k = 0; k < 7; ++k) {
            wait_until(at_edge(430 + 64 * k));
            d.byte(in[k], false, false, 4);
        }
        wait_until(at_edge(900));
        d.bus->chip_select(false, SC_ZERO_TIME);
        wait_until(at_edge(910));
        unbound->settle();
    }
};

// ---- HOST_WROTE through a boot load: an instruction memory word, a mailbox word, another
// instruction memory word. The host is one driver, so both rungs run the same bytes. ------------

// A boot port that keeps the time of each word.
struct boot_count final : sc_module, S::boot_port_if {
    std::vector<sc_time> writes;
    explicit boot_count(sc_module_name n) : sc_module(n) {}
    bool write_word(std::uint8_t, std::uint32_t, const sc_time& delay) override {
        writes.push_back(sc_time_stamp() + delay);
        return true;
    }
    bool read_word(std::uint8_t, std::uint32_t&) const override { return true; }
};

struct host_wrote_run {
    std::vector<std::uint32_t> status;   // before each word's last byte; after it; after the deselect
    std::vector<std::size_t> writes;     // words the boot port has at the same points
};
constexpr std::uint8_t host_wrote_commands[3] = {0x02, 0x10, 0x02};

std::uint32_t debug_status(initiator& cpu) {
    std::uint32_t v = ~0u;
    CHECK_EQ(dbg(cpu, tlm::TLM_READ_COMMAND, STATUS, v), 4u);
    return v;
}

struct host_wrote_lt final : sc_module {
    scripted_control frame;
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> spis;
    driver host_{"host"};
    initiator scpu{"scpu"}; // debug reads only: the CPU is held in reset while boot_hold = 1
    boot_count port{"port"};
    host_wrote_run out;
    host_wrote_lt(sc_module_name n, ctrl_state running)
        : sc_module(n), frame(make_frame({{1, running}})) {
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults, T);
        host_.bus.bind(spis->spi);
        scpu.socket.bind(spis->socket);
        spis->boot(port);
        SC_THREAD(run);
    }
    void look() {
        out.status.push_back(debug_status(scpu));
        out.writes.push_back(port.writes.size());
    }
    // Each transaction starts 500 cycles after the last; its word's last sample acts 393 edges in.
    void run() {
        for (unsigned t = 0; t < 3; ++t) {
            const std::uint64_t c = 500 * t;
            wait_until(at_edge(c + 5));
            host_.bus->chip_select(true, SC_ZERO_TIME);
            const std::uint8_t bytes[] = {host_wrote_commands[t], 0x03, 1, 2, 3, 4};
            for (unsigned k = 0; k < 6; ++k) {
                wait_until(at_edge(c + 10 + 64 * k));
                host_.byte(bytes[k], false, false, 4);
            }
            // One clock before the word's edge, half a clock after it, and after the deselect.
            wait_until(at_edge(c + 392));
            look();
            wait_until(at_edge(c + 393) + T / 2.0);
            look();
            wait_until(at_edge(c + 400));
            host_.bus->chip_select(false, SC_ZERO_TIME);
            wait_until(at_edge(c + 450));
            look();
        }
    }
};

struct host_wrote_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<S::ut> spis;
    driver host_{"host"};
    initiator scpu{"scpu"};
    boot_count port{"port"};
    host_wrote_run out;
    host_wrote_ut(sc_module_name n, bool held) : sc_module(n), held_(held) {
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        host_.bus.bind(spis->spi);
        scpu.socket.bind(spis->socket);
        spis->boot(port);
        SC_THREAD(run);
    }
    void look() {
        out.status.push_back(debug_status(scpu));
        out.writes.push_back(port.writes.size());
    }
    void run() {
        spis->reset();
        spis->set_boot_hold(held_);
        for (const std::uint8_t command : host_wrote_commands) {
            host_.bus->chip_select(true, SC_ZERO_TIME);
            for (const std::uint8_t b : {command, std::uint8_t(3), std::uint8_t(1), std::uint8_t(2),
                                         std::uint8_t(3)})
                host_.byte(b, false, false, 4, SC_ZERO_TIME);
            look();
            host_.byte(4, false, false, 4, SC_ZERO_TIME); // the word completes within this call
            look();
            host_.bus->chip_select(false, SC_ZERO_TIME);
            look();
        }
    }

private:
    bool held_;
};

// ---- LT: a host ahead of simulated time. ----------------------------------------------------

// Every call is made at time 0, its time given as the delay (temporal decoupling). The byte after
// the word starts past the word's edge, so the view applies that edge inside the call and passes
// the boot port the delay to it.
struct ahead_lt final : sc_module {
    struct recorder final : sc_module, S::boot_port_if {
        std::vector<std::pair<sc_time, std::uint32_t>> writes;
        explicit recorder(sc_module_name n) : sc_module(n) {}
        bool write_word(std::uint8_t, std::uint32_t word, const sc_time& delay) override {
            writes.emplace_back(sc_time_stamp() + delay, word);
            return true;
        }
        bool read_word(std::uint8_t, std::uint32_t& word) const override {
            word = 0;
            return true;
        }
    };
    scripted_control frame{make_frame({{1, HOLD}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> spis;
    recorder port{"port"};
    driver host_{"host"};
    explicit ahead_lt(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults, T);
        host_.bus.bind(spis->spi);
        spis->boot(port);
        SC_THREAD(run);
    }
    void run() {
        host_.bus->chip_select(true, at_edge(5));
        const std::uint8_t out[] = {0x02, 0x07, 1, 2, 3, 4, 0}; // the word completes on 393
        for (unsigned k = 0; k < 7; ++k)
            host_.byte(out[k], false, false, 4, T, at_edge(10 + 64 * k));
    }
};

// ---- UT: the select waits for the first byte; a fast clock is refused. -----------------------

struct edges_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<S::ut> spis;
    driver host_{"host"};
    initiator scpu{"scpu"};
    std::uint32_t before_byte = 99, after_byte = 99, after_deselect = 99;
    std::uint8_t id = 99, fast_reply = 99;
    explicit edges_ut(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        host_.bus.bind(spis->spi);
        scpu.socket.bind(spis->socket);
        SC_THREAD(run);
    }
    void run() {
        spis->reset();
        host_.bus->chip_select(true, SC_ZERO_TIME);
        before_byte = scpu.read(STATUS);
        host_.byte(0x9F, false, false, 4, SC_ZERO_TIME);
        after_byte = scpu.read(STATUS);
        host_.byte(0x00, false, false, 4, SC_ZERO_TIME);
        id = host_.byte(0x00, false, false, 4, SC_ZERO_TIME); // byte 2: 0x4B
        fast_reply = host_.byte(0x00, false, false, 2, SC_ZERO_TIME);
        host_.bus->chip_select(false, SC_ZERO_TIME);
        after_deselect = scpu.read(STATUS);
    }
};

// ---- Parameters: unsupported values are refused at end of elaboration. ---------------------

struct params_bench final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> a;
    std::unique_ptr<S::ut> b, c;
    explicit params_bench(sc_module_name n) : sc_module(n) {
        a = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults, T);
        b = std::make_unique<S::ut>("spis1", D::soc_spis0, manifest_identity(), faults);
        c = std::make_unique<S::ut>("spis2", D::soc_spis0, manifest_identity(), faults);
    }
};

// Exactly one fault: an answer that differs from what the slave drove, first in `cycle`.
bool one_mismatch(const sticky_fault_sink& s, std::uint64_t cycle) {
    if (s.count() == 1 && s.first()->code == "answer-mismatch" &&
        s.first()->kind == fault_kind::model_fault && s.first()->cycle == cycle)
        return true;
    std::fprintf(stderr, "  %llu fault(s); first %s in cycle %llu\n",
                 static_cast<unsigned long long>(s.count()), s.first() ? s.first()->code.c_str() : "-",
                 static_cast<unsigned long long>(s.first() ? s.first()->cycle : 0));
    return false;
}

bool only_refusal(const view_base& v, const char* param) {
    return v.refusals().size() == 1 && v.refusals().front().find(param) != std::string::npos;
}

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    auto broker = cci::cci_get_global_broker(cci::cci_originator("sc_main"));
    broker.set_preset_cci_value("bad.spis0.mailbox_words", cci::cci_value(8u));
    broker.set_preset_cci_value("bad.spis1.host_write_wins", cci::cci_value(false));
    broker.set_preset_cci_value("bad.spis2.synchronizer_stages", cci::cci_value(3u));

    s2s_lt lt("lt");
    s2s_ut ut("ut");
    boot_lt blt("blt");
    boot_ut but("but");
    late_lt late("late", finish::access);
    late_lt late_settle("late_settle", finish::settle);
    late_lt late_ahead("late_ahead", finish::ahead);
    using plan = disturbed_lt::plan;
    auto disturbed = [](std::uint64_t reset, bool known) {
        plan p;
        p.reset = reset;
        p.known = known;
        return p;
    };
    disturbed_lt calm("calm", plan{});
    plan long_reset;
    long_reset.base = 100;
    long_reset.power_on = 40;
    disturbed_lt calm_late("calm_late", long_reset);
    disturbed_lt known147("known147", disturbed(147, true));
    disturbed_lt known180("known180", disturbed(180, true));
    disturbed_lt known181("known181", disturbed(181, true));
    disturbed_lt late147("late147", disturbed(147, false));
    disturbed_lt late204("late204", disturbed(204, false));
    disturbed_lt late205("late205", disturbed(205, false));
    plan go_on = disturbed(147, false);
    go_on.more = true;
    disturbed_lt late_more("late_more", go_on);
    plan cut;
    cut.deselect = 170;
    disturbed_lt deselected("deselected", cut);
    undefined_lt ulr("ulr");
    undefined_ut uut("uut");
    overlong_ut overlong("overlong");
    misfit_lt misfit("misfit");
    edges_ut edges("edges");
    ahead_lt ahead("ahead");
    host_wrote_lt wrote_lt_held("wrote_lt_held", HOLD), wrote_lt("wrote_lt", RUN);
    host_wrote_ut wrote_ut_held("wrote_ut_held", true), wrote_ut("wrote_ut", false);
    params_bench bad("bad");
    sc_start(at_edge(60000));

    // What the SPI-to-SPI script must give, typed by hand.
    const bytes_t want_id = {0, 0, 0x4B, 0x53, 0x4F, 0x43}; // "KSOC" in bytes 2 to 5
    auto check_s2s = [&](const s2s_result& r) {
        CHECK_EQ(r.id.size(), 4u);
        for (std::uint32_t m = 0; m < r.id.size(); ++m) {
            CHECK(r.id[m] == want_id);
            CHECK_EQ(r.selected[m], SELECTED);
            CHECK(r.wrote[m] == bytes_t(66, 0)); // WRITE_MBOX returns nothing (MISO = 0)
            bytes_t want_read{0, 0, 0};
            for (unsigned i = 0; i < 64; ++i) want_read.push_back(pattern(mode_order[m], i));
            CHECK(r.read[m] == want_read);
            for (unsigned k = 0; k < 16; ++k) CHECK_EQ(r.mbox[m][k], le(want_read, 3 + 4 * k));
            CHECK_EQ(r.status[m], HW);
        }
    };

    add_case("SPIS-01, SPIS-02, SPIS-04, SPIS-05, SPIS-07, section 6 READ_ID at LT: 64 bytes the "
             "SPI master writes into the mailbox read back unchanged in each of the 4 modes, at "
             "clk / 8; READ_ID answers KSOC", [&] {
        check_s2s(lt.out);
        CHECK_EQ(lt.final_status, 0u);
        // The provisional labels cover the two points SPIS-09 does not name, and HOST_WROTE.
        CHECK((lt.spis->deviations() ==
               ids_t{"PROVISIONAL-SPI-SLAVE-CAPTURE-AND-PIN-ORDER",
                     "PROVISIONAL-SPI-SLAVE-HOST-WROTE-MAILBOX-ONLY", "LT-SPI-SLAVE-ANSWER-AT-START"}));
        CHECK(!fired(*lt.spis, "SPI-SLAVE-CLOCK-LEVEL-LATE"));
        CHECK(lt.faults.empty());
        const auto st = stats_of(*lt.spis);
        CHECK(has(st, "\"ip\":\"spi_slave\""));
        CHECK(has(st, "\"rung\":\"lt\""));
        CHECK(has(st, "\"bus_transfers\":556,\"refused_transfers\":0,\"selections\":12,"
                      "\"deselections\":12,\"bytes_received\":556,\"write_imem\":0,"
                      "\"read_imem\":0,\"write_mbox\":4,\"read_mbox\":4,\"read_id\":4,"
                      "\"unknown_commands\":0,\"undefined_indexes\":0,"
                      "\"overlong_transactions\":0,\"imem_words_written\":0,"
                      "\"imem_words_ignored\":0,\"imem_words_read\":0,"
                      "\"mbox_words_written\":64,"));
        CHECK(has(st, "\"discarded_words\":0,\"mode_forced\":0,\"host_write_wins\":0,"
                      "\"host_wrote_set_wins\":0,\"boot_port_writes\":0,"
                      "\"boot_port_refusals\":0,\"answer_mismatches\":0"));
    });
    add_case("Contract 3 cross-rung equivalence: the same SPI-to-SPI script gives the same bytes, "
             "mailbox and STATUS at UT as at LT; UT-SPI-SLAVE-IN-CALL and "
             "UT-SPI-SLAVE-SELECT-AT-FIRST-BYTE are declared", [&] {
        check_s2s(ut.out);
        CHECK(ut.out.id == lt.out.id);
        CHECK(ut.out.read == lt.out.read);
        CHECK(ut.out.mbox == lt.out.mbox);
        CHECK_EQ(ut.spis->deviations().size(), 4u);
        CHECK(fired(*ut.spis, "PROVISIONAL-SPI-SLAVE-CAPTURE-AND-PIN-ORDER"));
        CHECK(fired(*ut.spis, "PROVISIONAL-SPI-SLAVE-HOST-WROTE-MAILBOX-ONLY"));
        CHECK(fired(*ut.spis, "UT-SPI-SLAVE-IN-CALL"));
        CHECK(fired(*ut.spis, "UT-SPI-SLAVE-SELECT-AT-FIRST-BYTE"));
        CHECK(ut.faults.empty());
        const auto st = stats_of(*ut.spis);
        CHECK(has(st, "\"rung\":\"ut\""));
        CHECK(has(st, "\"bus_transfers\":556,\"refused_transfers\":0,\"selections\":12,"));
        CHECK(has(st, "\"mbox_words_written\":64,"));
    });

    // What the boot script must give.
    auto check_boot = [&](const boot_result& r) {
        CHECK(r.wrote == bytes_t(34, 0));
        CHECK(r.illegal == bytes_t(8, 0)); // BOOT-01: MISO 0
        CHECK(r.cut == bytes_t(8, 0));
        bytes_t want{0, 0, 0}; // BOOT-05: 0 through command, index and dummy
        for (unsigned i = 0; i < 32; ++i) want.push_back(program(i));
        CHECK(r.read == want); // BOOT-04: byte for byte
        CHECK(r.read_cut == (bytes_t{0, 0, 0, 0xA0, 0xA1, 0xA2, 0xA3, 0, 0, 0, 0}));
        CHECK_EQ(r.imem.size(), 11u);
        if (r.imem.size() == 11) {
            for (unsigned k = 0; k < 8; ++k) CHECK_EQ(r.imem[k], le(want, 3 + 4 * k));
            CHECK_EQ(r.imem[8], 0xA3A2A1A0u);
            CHECK_EQ(r.imem[9], 0u);  // BOOT-02: no partial word
            CHECK_EQ(r.imem[10], 0u); // BOOT-01: the illegal command wrote nothing
        }
    };
    add_case("Section 6, MEM-02, BOOT-01 to BOOT-05 at LT: a program written through the boot "
             "port reads back byte for byte; an illegal command and a short transaction have no "
             "effect; each word reaches the boot port on the edge that acts on its last sampling "
             "SCLK edge (SPIS-09)", [&] {
        check_boot(blt.out);
        // Words complete 63 edges after their last byte starts (mode 0, half period 4), and the
        // byte starts on the edge after its TXDATA store.
        const auto& s = blt.h.starts;
        CHECK_EQ(blt.port.writes.size(), 9u);
        if (blt.port.writes.size() == 9 && s.size() > 47) {
            for (unsigned k = 0; k < 8; ++k) {
                CHECK_EQ(unsigned(blt.port.writes[k].index), 0x10u + k);
                CHECK(blt.port.writes[k].at == at_edge(s[4 * k + 5] + 64));
            }
            CHECK_EQ(unsigned(blt.port.writes[8].index), 0x20u);
            CHECK(blt.port.writes[8].at == at_edge(s[34 + 8 + 5] + 64));
        }
        CHECK(blt.faults.empty());
        const auto st = stats_of(*blt.spis);
        CHECK(has(st, "\"write_imem\":2,\"read_imem\":2,"));
        CHECK(has(st, "\"unknown_commands\":1,\"undefined_indexes\":0,\"overlong_transactions\":0,"
                      "\"imem_words_written\":9,\"imem_words_ignored\":0,"));
        CHECK(has(st, "\"discarded_words\":1,\"mode_forced\":0,"));
        CHECK(has(st, "\"boot_port_writes\":9,\"boot_port_refusals\":0,"));
    });
    add_case("Contract 3 cross-rung equivalence: the same boot script gives the same bytes and "
             "instruction memory at UT as at LT", [&] {
        check_boot(but.out);
        CHECK(but.out.read == blt.out.read);
        CHECK(but.out.imem == blt.out.imem);
        CHECK_EQ(but.port.writes.size(), 9u);
        CHECK(but.faults.empty());
        CHECK(has(stats_of(*but.spis), "\"boot_port_writes\":9,\"boot_port_refusals\":0"));
    });
    add_case("LT-SPI-SLAVE-LATE-SNAP: a byte that starts before the slave sets the mailbox byte it "
             "sends is declared; a core write that changes the byte is a model fault at the first "
             "sample that differs", [&] {
        CHECK(late.got == (bytes_t{0, 0, 0, 0x44}));
        CHECK(fired(*late.spis, "LT-SPI-SLAVE-LATE-SNAP"));
        CHECK(has(stats_of(*late.spis), "\"answer_mismatches\":1"));
        bool seen = false;
        for (const auto& l : late.spis->functional_core().loads())
            if (l.edge == 205) seen = l.byte == 0x66 && l.mailbox;
        CHECK(seen);
        // 0x44 was answered and 0x66 sent: the third sample, 202 + 24 - 1, is the first to differ.
        CHECK(one_mismatch(late.faults, 225));
    });
    add_case("LT-SPI-SLAVE-LATE-SNAP at the platform's final settle: with no slave access or bus "
             "call after the load, the settle reports and counts the changed byte", [&] {
        CHECK(late_settle.got == (bytes_t{0, 0, 0, 0x44}));
        CHECK(has(stats_of(*late_settle.spis), "\"answer_mismatches\":1"));
        bool seen = false;
        for (const auto& l : late_settle.spis->functional_core().loads())
            if (l.edge == 205) seen = l.byte == 0x66 && l.mailbox;
        CHECK(seen);
        CHECK(one_mismatch(late_settle.faults, 225));
    });
    add_case("LT-SPI-SLAVE-LATE-SNAP ahead of simulated time: an access whose cycle lies past the "
             "first sample that differs reports and counts the byte before it returns", [&] {
        CHECK(late_ahead.got == (bytes_t{0, 0, 0, 0x44}));
        CHECK(has(late_ahead.at_once, "\"answer_mismatches\":1"));
        CHECK(one_mismatch(late_ahead.faults, 225));
    });
    add_case("RST-01 at LT: a reset known when a byte starts gives the host the levels the pins "
             "carry at its samples: the slave's bits before the reset edge, 0 from it on", [&] {
        for (const auto* b : {&calm, &calm_late, &known147, &known180, &known181}) {
            CHECK(b->faults.empty());
            CHECK(has(stats_of(*b->spis), "\"answer_mismatches\":0"));
            CHECK(fired(*b->spis, "LT-SPI-SLAVE-ANSWER-AT-START"));
        }
        CHECK(calm.got == (bytes_t{0, 0, 0x4B}));
        CHECK(calm_late.got == (bytes_t{0, 0, 0x4B})); // after a power-on reset of 40 cycles
        CHECK(known147.got == (bytes_t{0, 0, 0x00})); // edge 148: before the first sample (149)
        CHECK(known180.got == (bytes_t{0, 0, 0x40})); // edge 181: the fifth sample reads 0
        CHECK(known181.got == (bytes_t{0, 0, 0x48})); // edge 182: the fifth sample reads its bit
    });
    add_case("RST-01 at LT: a reset published after a byte started cannot change the host's answer; "
             "the settle reports it as one model fault at the first sample that differs, with no "
             "later access or bus call", [&] {
        CHECK(late147.got == (bytes_t{0, 0, 0x4B}));
        CHECK(one_mismatch(late147.faults, 157)); // the first sample answered 1
        CHECK(has(stats_of(*late147.spis), "\"model_faults\":1,"));
        CHECK(has(stats_of(*late147.spis), "\"answer_mismatches\":1"));
        CHECK(late204.got == (bytes_t{0, 0, 0x4B}));
        CHECK(one_mismatch(late204.faults, 205)); // edge 205: only the last sample differs
        CHECK(late205.got == (bytes_t{0, 0, 0x4B}));
        CHECK(late205.faults.empty()); // edge 206: the byte was read whole
        CHECK(has(stats_of(*late205.spis), "\"answer_mismatches\":0"));
        // The next byte is answered from the slave's state after the reset: right, and no new fault.
        CHECK(late_more.got == (bytes_t{0, 0, 0x4B, 0x00}));
        CHECK(one_mismatch(late_more.faults, 157));
    });
    add_case("SPIS-02 at LT: a deselect in the middle of a byte ends what the slave drives; the "
             "answer already given is reported as one model fault", [&] {
        CHECK(deselected.got == (bytes_t{0, 0, 0x4B}));
        CHECK(one_mismatch(deselected.faults, 181)); // MISO is 0 from edge 173
    });
    auto check_undefined = [&](const undefined_result& r, const sticky_fault_sink& faults,
                               const view_base& v) {
        CHECK(r.miso == (std::vector<bytes_t>{bytes_t(6, 0), bytes_t(7, 0),
                                              {0, 0, 0, 0x78, 0x56, 0x34, 0x12}}));
        CHECK(r.mbox == (std::vector<std::uint32_t>{0x12345678, 0xFFFFFFFF}));
        CHECK_EQ(r.status, 0u); // HOST_WROTE stays clear
        CHECK_EQ(faults.count(), 2u);
        CHECK(faults.first() && faults.first()->code == "mailbox-index-undefined" &&
              faults.first()->kind == fault_kind::initiator_contract);
        if (faults.first()) {
            CHECK(has(faults.first()->detail, "WRITE_MBOX names mailbox register 16;"));
            CHECK(has(faults.first()->detail, "it writes nothing"));
        }
        const auto st = stats_of(v);
        CHECK(has(st, "\"contract_errors\":2,"));
        CHECK(has(st, "\"write_mbox\":1,\"read_mbox\":2,"));
        CHECK(has(st, "\"undefined_indexes\":2,\"overlong_transactions\":0,"));
        CHECK(has(st, "\"mbox_words_written\":0,\"mbox_words_read\":2,\"discarded_words\":0,"));
    };
    add_case("Section 6 at LT: WRITE_MBOX and READ_MBOX of a register above 15 are faults; no "
             "register changes, HOST_WROTE stays clear and the host reads 0", [&] {
        check_undefined(ulr.out, ulr.faults, *ulr.spis);
        // Select at 3, the register byte from 76: its last sample acts 63 edges later.
        CHECK(ulr.faults.first() && ulr.faults.first()->cycle == 139u);
    });
    add_case("Contract 3 cross-rung equivalence: the same undefined commands give the same faults, "
             "registers and bytes at UT as at LT", [&] {
        check_undefined(uut.out, uut.faults, *uut.spis);
    });
    add_case("A transaction longer than 65,535 bytes is a fault at its byte 65,536, and nothing is "
             "written from there on", [&] {
        CHECK_EQ(overlong.before, 0u);
        CHECK_EQ(overlong.words_before, 16383u);
        CHECK_EQ(overlong.words_after, 16383u);
        CHECK_EQ(overlong.faults.count(), 1u);
        CHECK(overlong.faults.first() &&
              overlong.faults.first()->code == "spi-transaction-overlong" &&
              overlong.faults.first()->kind == fault_kind::initiator_contract);
        CHECK(has(stats_of(*overlong.spis), "\"overlong_transactions\":1,"));
    });
    add_case("SPIS-01, BOOT-05 at LT: a clock faster than clk / 8 is an initiator-contract fault "
             "and the byte is refused; a byte on another clock, or a byte or chip-select change off "
             "a clock edge, is a model fault (bus-timing)", [&] {
        CHECK_EQ(misfit.fast_faults.count(), 1u);
        CHECK(misfit.fast_faults.first() &&
              misfit.fast_faults.first()->code == "spi-clock-too-fast" &&
              misfit.fast_faults.first()->kind == fault_kind::initiator_contract);
        CHECK_EQ(unsigned(misfit.fast_reply), 0u);
        CHECK(has(stats_of(*misfit.fast), "\"bus_transfers\":1,\"refused_transfers\":1,"));
        CHECK_EQ(misfit.clock_faults.count(), 3u); // another clock; a byte and a deselect off an edge
        CHECK(misfit.clock_faults.first() && misfit.clock_faults.first()->code == "bus-timing" &&
              misfit.clock_faults.first()->kind == fault_kind::model_fault);
        CHECK_EQ(misfit.other_clock->functional_core().counted().bytes_received, 0u);
    });
    add_case("SPI-SLAVE-CLOCK-LEVEL-LATE at LT: the host's SCLK idle level, placed after the "
             "slave has run past the select, is declared; before the host's first call the slave "
             "is deselected", [&] {
        CHECK_EQ(misfit.level_before, 0u);
        CHECK_EQ(misfit.level_status, SELECTED);
        CHECK(fired(*misfit.level, "SPI-SLAVE-CLOCK-LEVEL-LATE"));
        CHECK(misfit.level_faults.empty());
    });
    add_case("MEM-02 at LT: a WRITE_IMEM word or READ_IMEM capture under boot_hold with the boot "
             "port unbound is a model fault on its edge, counted as a refusal", [&] {
        CHECK_EQ(misfit.boot_faults.count(), 3u);
        CHECK(misfit.boot_faults.first() &&
              misfit.boot_faults.first()->code == "boot-port-unbound" &&
              misfit.boot_faults.first()->kind == fault_kind::model_fault &&
              misfit.boot_faults.first()->cycle == 393u);
        CHECK(has(stats_of(*misfit.unbound), "\"read_imem\":1,"));
        CHECK(has(stats_of(*misfit.unbound), "\"imem_words_written\":1,\"imem_words_ignored\":0,"
                                             "\"imem_words_read\":2,"));
        CHECK(has(stats_of(*misfit.unbound), "\"boot_port_writes\":0,\"boot_port_refusals\":3,"));
    });
    add_case("MEM-02 at LT: a host ahead of simulated time has its WRITE_IMEM word reach the boot "
             "port stamped with the word's own edge", [&] {
        CHECK_EQ(ahead.port.writes.size(), 1u);
        if (ahead.port.writes.size() == 1) {
            CHECK(ahead.port.writes[0].first == at_edge(393));
            CHECK_EQ(ahead.port.writes[0].second, 0x04030201u);
        }
        CHECK(ahead.faults.empty());
    });
    // HOST_WROTE before each word's edge, from it on and after the deselect: 0 through the first
    // WRITE_IMEM word, 1 from the mailbox word on, still 1 through the second WRITE_IMEM word.
    const std::vector<std::uint32_t> want_status{SELECTED, SELECTED, 0,
                                                 SELECTED, SELECTED | HW, HW,
                                                 SELECTED | HW, SELECTED | HW, HW};
    const std::vector<std::size_t> held_writes{0, 1, 1, 1, 1, 1, 1, 2, 2}, no_writes(9, 0);
    add_case("Section 8 HOST_WROTE, MEM-02, SPIS-09 at LT: a WRITE_IMEM word is written on its edge and "
             "leaves HOST_WROTE as it is, 0 or 1, there and after it; so does a word ignored "
             "without boot_hold", [&] {
        CHECK(wrote_lt_held.out.status == want_status);
        CHECK(wrote_lt_held.out.writes == held_writes);
        CHECK(wrote_lt_held.port.writes == (std::vector<sc_time>{at_edge(393), at_edge(1393)}));
        CHECK(wrote_lt.out.status == want_status);
        CHECK(wrote_lt.out.writes == no_writes);
        CHECK(has(stats_of(*wrote_lt.spis), "\"imem_words_written\":0,\"imem_words_ignored\":2,"));
        CHECK(wrote_lt_held.faults.empty() && wrote_lt.faults.empty());
    });
    add_case("Section 8 HOST_WROTE, MEM-02, SPIS-09 at UT: a WRITE_IMEM word is written within its "
             "last byte's call and leaves HOST_WROTE as it is, 0 or 1; so does a word ignored without "
             "boot_hold", [&] {
        CHECK(wrote_ut_held.out.status == want_status);
        CHECK(wrote_ut_held.out.writes == held_writes);
        CHECK(wrote_ut.out.status == want_status);
        CHECK(wrote_ut.out.writes == no_writes);
        CHECK(has(stats_of(*wrote_ut.spis), "\"imem_words_written\":0,\"imem_words_ignored\":2,"));
        CHECK(wrote_ut_held.faults.empty() && wrote_ut.faults.empty());
    });
    add_case("UT: a select takes effect at the host's first byte (STATUS.SELECTED reads 0 before "
             "it); a clock faster than clk / 8 is refused", [&] {
        CHECK_EQ(edges.before_byte, 0u);
        CHECK_EQ(edges.after_byte, SELECTED);
        CHECK_EQ(unsigned(edges.id), 0x4Bu);
        CHECK_EQ(unsigned(edges.fast_reply), 0u);
        CHECK_EQ(edges.after_deselect, 0u);
        CHECK(fired(*edges.spis, "UT-SPI-SLAVE-SELECT-AT-FIRST-BYTE"));
        CHECK_EQ(edges.faults.count(), 1u);
        CHECK(edges.faults.first() && edges.faults.first()->code == "spi-clock-too-fast");
        CHECK(has(stats_of(*edges.spis), "\"bus_transfers\":4,\"refused_transfers\":1,"));
        CHECK(has(stats_of(*edges.spis), "\"bytes_received\":3,"));
    });
    add_case("C5: an unsupported value of each slave parameter is refused at end of elaboration, "
             "with its reason; the defaults are accepted", [&] {
        CHECK(only_refusal(*bad.a, "mailbox_words"));
        CHECK(only_refusal(*bad.b, "host_write_wins"));
        CHECK(only_refusal(*bad.c, "synchronizer_stages"));
        CHECK(lt.spis->refusals().empty());
        CHECK(ut.spis->refusals().empty());
        CHECK(broker.get_unconsumed_preset_values().empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
