// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : boot_host_test.cpp
// Created     : 2026-12-02
// Description : SPI boot host device test against the SPI slave views.
// =============================================================================
// SPI boot host test device on the SPI slave, at UT and at LT: under boot_hold it checks READ_ID,
// loads a program into the instruction memory over WRITE_IMEM and reads it back byte for byte
// (section 6 steps 2 and 3, BOOT-04), in mode 0 whatever mode it was set to; without boot_hold
// the read-back shows the words were ignored; an image larger than the instruction memory is
// refused before any byte is sent; a device that does not answer KSOC receives no program; the
// mailbox commands work in each of the 4 modes and wrap 15 to 0; at LT each transaction starts on
// a clock edge and takes the host's timing; each frame carries the host's mode and clock, and the
// time it claims is the time the host spends on it, up to the longest half period; a timing or a
// transaction that simulated time cannot hold is refused before spis_cs_n falls. Modes 0
// and 3 shift and sample on the same spis_sclk edges, as do modes 1 and 2, so the tests that need a
// wrong mode to fail use mode 1 against mode 0. Expected values are typed by hand from Spec v1.2.1
// (section 6 boot sequence and command set, BOOT-03, BOOT-04, MEM-02; section 8 SPI slave table,
// SPIS-01, SPIS-04, SPIS-05, SPIS-06; decision D1).
#include "../../ip/common/bus.hpp"
#include "../../ip/common/check.hpp"
#include "../../ip/common/manifest_identity.hpp"

#include <kalam/devices/spi_boot_host.hpp>
#include <kalam/devices/spi_loopback.hpp>
#include <kalam/ip/memory/memory_views.hpp>
#include <kalam/ip/spis/spis_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <vector>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace S = kalam::ip::spis;
namespace MEM = kalam::ip::memory;
namespace D = kalam::regs::generated;
using kalam::devices::spi_boot_host;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false}, HOLD{true, true, false};
constexpr std::uint32_t MBOX0 = 0x00, CFG = 0x40;

using bytes_t = std::vector<std::uint8_t>;
using words_t = std::vector<std::uint32_t>;

sc_time at_edge(std::uint64_t k) { return T * static_cast<double>(k); }

scripted_control make_frame(std::vector<std::pair<std::uint64_t, ctrl_state>> changes) {
    scripted_control f(RST, no_cycle - 1);
    for (const auto& [c, s] : changes) f.set_from(c, s);
    return f;
}

bool fired(const view_base& v, const std::string& id) {
    for (const auto& d : v.deviations())
        if (d == id) return true;
    return false;
}

// A program of `n` bytes.
bytes_t image(std::size_t n) {
    bytes_t b(n);
    for (std::size_t i = 0; i < n; ++i) b[i] = std::uint8_t(0x21u + 7u * i);
    return b;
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

// A test platform's boot port: words go to the instruction memory's boot backdoor.
struct boot_adapter final : sc_module, S::boot_port_if {
    initiator mem{"mem"};
    std::uint64_t writes = 0;
    explicit boot_adapter(sc_module_name n) : sc_module(n) {}
    bool write_word(std::uint8_t index, std::uint32_t word, const sc_time&) override {
        ++writes;
        std::uint32_t v = word;
        return dbg(mem, tlm::TLM_WRITE_COMMAND, 4u * index, v) == 4;
    }
    bool read_word(std::uint8_t index, std::uint32_t& word) const override {
        return dbg(const_cast<initiator&>(mem), tlm::TLM_READ_COMMAND, 4u * index, word) == 4;
    }
    std::uint32_t word(std::uint8_t index) const {
        std::uint32_t v = 0xFFFFFFFF;
        CHECK(read_word(index, v));
        return v;
    }
};

// ---- Section 6 steps 2 and 3, BOOT-04. ----------------------------------------------------------

struct load_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<S::ut> spis;
    std::unique_ptr<MEM::imem::ut> imem;
    boot_adapter port{"port"};
    spi_boot_host host{"host", SC_ZERO_TIME};
    spi_boot_host::load_report small, full, large;
    words_t after_small;
    std::uint64_t after_large_transactions = 0;
    explicit load_ut(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        imem = std::make_unique<MEM::imem::ut>("imem", manifest_identity(), faults, 1024);
        host.spi.bind(spis->spi);
        spis->boot(port);
        port.mem.socket.bind(imem->socket);
        SC_THREAD(script);
    }
    void script() {
        spis->reset();
        imem->reset();
        spis->set_boot_hold(true);
        imem->set_boot_hold(true);
        host.set_mode(1); // load() uses mode 0 all the same (SPIS-06)
        small = host.load(image(41));
        for (std::uint8_t k = 0; k < 12; ++k) after_small.push_back(port.word(k));
        full = host.load(image(1024));
        const auto before = host.transactions();
        large = host.load(image(1025));
        after_large_transactions = host.transactions() - before;
    }
};

struct load_lt final : sc_module {
    scripted_control frame{make_frame({{1, HOLD}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> spis;
    std::unique_ptr<MEM::imem::lt> imem;
    boot_adapter port{"port"};
    spi_boot_host host{"host", T};
    spi_boot_host::load_report rep;
    sc_time ended;
    words_t imem_after;
    explicit load_lt(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults,
                                       T);
        imem = std::make_unique<MEM::imem::lt>("imem", manifest_identity(), frame, faults, T, 1024);
        host.spi.bind(spis->spi);
        spis->boot(port);
        port.mem.socket.bind(imem->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(2) + T / 2.0); // between edges: the host starts on edge 3
        rep = host.load(image(41));
        ended = sc_time_stamp();
        for (std::uint8_t k = 0; k < 12; ++k) imem_after.push_back(port.word(k));
    }
};

// Without boot_hold the slave ignores the words and READ_IMEM returns 0 (section 6 table); with
// it again, the host's own mode returns after a load.
struct unheld_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<S::ut> spis;
    std::unique_ptr<MEM::imem::ut> imem;
    boot_adapter port{"port"};
    initiator scpu{"scpu"};
    spi_boot_host host{"host", SC_ZERO_TIME};
    spi_boot_host::load_report unheld, held;
    std::uint32_t word0 = 99;
    words_t mode1;
    explicit unheld_ut(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        imem = std::make_unique<MEM::imem::ut>("imem", manifest_identity(), faults, 1024);
        host.spi.bind(spis->spi);
        spis->boot(port);
        port.mem.socket.bind(imem->socket);
        scpu.socket.bind(spis->socket);
        SC_THREAD(script);
    }
    void script() {
        spis->reset();
        imem->reset();
        unheld = host.load(image(12));
        word0 = port.word(0);
        spis->set_boot_hold(true);
        imem->set_boot_hold(true);
        host.set_mode(1);
        held = host.load(image(12));
        spis->set_boot_hold(false);
        imem->set_boot_hold(false);
        scpu.write(CFG, 1);
        scpu.write(MBOX0 + 4 * 5, 0xCAFEF00D);
        mode1 = host.read_mbox(5, 1); // in mode 1 again
    }
};

// A device that is not a Kalam-SoC: the loopback answers READ_ID with the zeros sent.
struct stranger_ut final : sc_module {
    kalam::devices::spi_loopback loop{"loop"};
    spi_boot_host host{"host", SC_ZERO_TIME};
    spi_boot_host::load_report rep;
    explicit stranger_ut(sc_module_name n) : sc_module(n) {
        host.spi.bind(loop.spi);
        SC_THREAD(script);
    }
    void script() { rep = host.load(image(16)); }
};

// ---- What each frame carries. ------------------------------------------------------------------

// A device that records each frame and answers 0.
struct frame_recorder final : sc_module, kalam::ip::spim::spi_device_if {
    sc_export<kalam::ip::spim::spi_device_if> spi{"spi"};
    std::vector<kalam::ip::spim::spi_frame> frames;
    std::vector<sc_time> starts;                  // when each frame began
    std::vector<std::pair<bool, sc_time>> selects; // each chip-select change
    explicit frame_recorder(sc_module_name n) : sc_module(n) { spi.bind(*this); }
    void chip_select(bool s, const sc_time&) override { selects.push_back({s, sc_time_stamp()}); }
    std::uint8_t transfer(const kalam::ip::spim::spi_frame& f, const sc_time&) override {
        frames.push_back(f);
        starts.push_back(sc_time_stamp());
        return 0;
    }
};

// One byte in each mode; a load set to mode 2 (READ_ID only: no KSOC); one byte after it.
struct frames_lt final : sc_module {
    frame_recorder dev{"dev"};
    spi_boot_host host{"host", T};
    explicit frames_lt(sc_module_name n) : sc_module(n) {
        host.spi.bind(dev.spi);
        SC_THREAD(script);
    }
    void script() {
        for (std::uint8_t m = 0; m < 4; ++m) {
            host.set_mode(m);
            host.transaction({0x5A});
        }
        host.set_mode(2);
        host.load(image(4));
        host.transaction({0x01});
    }
};

// ---- The host's timing at its limits. ------------------------------------------------------------

using kalam::devices::spi_host_timing;

// Two bytes with no gaps at one half period: the second starts when the first one's 16 half periods
// end. 16 x half passes 2^32 at half = 2^28.
struct long_half_lt final : sc_module {
    const sc_time clock;
    frame_recorder dev{"dev"};
    spi_boot_host host;
    sc_time ended;
    long_half_lt(sc_module_name n, std::uint32_t half, const sc_time& c)
        : sc_module(n), clock(c), host("host", c, spi_host_timing{half, 0, 0, 0, 0}) {
        host.spi.bind(dev.spi);
        SC_THREAD(script);
    }
    void script() {
        host.transaction({0x01, 0x02});
        ended = sc_time_stamp();
    }
    // Every time is the true one: 16 x half clocks for each byte.
    bool true_times(std::uint64_t half) const {
        const auto byte = sc_time::from_value(16u * half * clock.value());
        return dev.frames.size() == 2 && dev.frames[0].duration == byte &&
               dev.frames[1].duration == byte && dev.frames[0].half == half &&
               dev.starts[1] - dev.starts[0] == byte && ended - dev.starts[0] == byte + byte;
    }
};

// Whether a host with this clock and timing is refused when it is built.
bool timing_refused(const char* name, const sc_time& clock, const spi_host_timing& t) {
    try {
        spi_boot_host h(name, clock, t);
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// A host whose every duration can be held, but whose transaction may not end inside simulated time.
// One clock is 2^56 ticks, so the 2^64 - 1 ticks hold 255 whole clocks; a byte at clk / 8 is 64.
struct far_lt final : sc_module {
    frame_recorder dev{"dev"};
    spi_boot_host host;
    const std::size_t bytes;
    const sc_time start;
    bool refused = false;
    std::uint64_t sent_at_refusal = 99;
    far_lt(sc_module_name n, const spi_host_timing& t, std::size_t count,
           const sc_time& from = SC_ZERO_TIME)
        : sc_module(n), host("host", sc_time::from_value(std::uint64_t(1) << 56), t), bytes(count),
          start(from) {
        host.spi.bind(dev.spi);
        SC_THREAD(script);
    }
    void script() {
        if (start != SC_ZERO_TIME) wait(start);
        try {
            host.transaction(bytes_t(bytes, 0)); // when it fits, the test ends inside it
        } catch (const std::overflow_error&) {
            refused = true;
            sent_at_refusal = host.bytes_sent() + host.transactions();
        }
    }
    bool refused_unsent() const {
        return refused && dev.selects.empty() && dev.frames.empty() && sent_at_refusal == 0;
    }
    bool under_way() const { return !refused && dev.selects.size() == 1; }
};

// ---- The mailbox commands in each mode (SPIS-04, SPIS-05). --------------------------------------

constexpr std::uint8_t mode_order[4] = {0, 2, 1, 3};

struct mbox_result {
    std::vector<words_t> read;  // READ_MBOX 0, 16 words, per mode
    std::vector<words_t> wrap;  // MBOX14, MBOX15, MBOX0 after WRITE_MBOX from 14, per mode
    std::vector<std::array<std::uint8_t, 4>> id;
};

std::uint32_t mword(unsigned mode, unsigned k) { return 0x01020304u * (k + 1) ^ (mode << 28); }

void mbox_script(spi_boot_host& host, initiator& scpu, mbox_result& out, bool lt) {
    for (const auto mode : mode_order) {
        scpu.write(CFG, mode); // applied at the next select (SPIS-05)
        if (lt) wait(T);
        host.set_mode(mode);
        out.id.push_back(host.read_id());
        words_t w;
        for (unsigned k = 0; k < 16; ++k) w.push_back(mword(mode, k));
        host.write_mbox(0, w);
        out.read.push_back(host.read_mbox(0, 16));
        host.write_mbox(14, {0xA0A0A0A0u + mode, 0xB0B0B0B0u + mode, 0xC0C0C0C0u + mode});
        words_t r;
        for (const std::uint32_t k : {14u, 15u, 0u}) {
            r.push_back(scpu.read(MBOX0 + 4 * k));
            if (lt) wait(T);
        }
        out.wrap.push_back(r);
    }
}

struct mbox_lt final : sc_module {
    scripted_control frame{make_frame({{1, RUN}})};
    sticky_fault_sink faults;
    std::unique_ptr<S::lt> spis;
    initiator scpu{"scpu"};
    spi_boot_host host{"host", T};
    mbox_result out;
    explicit mbox_lt(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::lt>("spis0", D::soc_spis0, manifest_identity(), frame, faults,
                                       T);
        host.spi.bind(spis->spi);
        scpu.socket.bind(spis->socket);
        SC_THREAD(script);
    }
    void script() {
        wait_until(at_edge(1));
        mbox_script(host, scpu, out, true);
    }
};

struct mbox_ut final : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<S::ut> spis;
    initiator scpu{"scpu"};
    spi_boot_host host{"host", SC_ZERO_TIME};
    mbox_result out;
    explicit mbox_ut(sc_module_name n) : sc_module(n) {
        spis = std::make_unique<S::ut>("spis0", D::soc_spis0, manifest_identity(), faults);
        host.spi.bind(spis->spi);
        scpu.socket.bind(spis->socket);
        SC_THREAD(script);
    }
    void script() {
        spis->reset();
        mbox_script(host, scpu, out, false);
    }
};

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);

    load_ut lut("lut");
    load_lt llt("llt");
    unheld_ut unheld("unheld");
    stranger_ut stranger("stranger");
    frames_lt frames("frames");
    mbox_lt mlt("mlt");
    mbox_ut mut("mut");
    const sc_time ns(1, SC_NS);
    // Each pair differs by one clock (or one byte): 255 clocks fit, 256 do not.
    far_lt far_bytes("far_bytes", {4, 0, 0, 0, 0}, 4), near_bytes("near_bytes", {4, 0, 0, 0, 0}, 3);
    far_lt far_setup("far_setup", {4, 64, 0, 0, 0}, 3), near_setup("near_setup", {4, 63, 0, 0, 0}, 3);
    far_lt far_gap("far_gap", {4, 0, 32, 0, 0}, 3), near_gap("near_gap", {4, 0, 31, 0, 0}, 3);
    far_lt far_hold("far_hold", {4, 0, 0, 64, 0}, 3), near_hold("near_hold", {4, 0, 0, 63, 0}, 3);
    far_lt far_idle("far_idle", {4, 0, 0, 0, 64}, 3), near_idle("near_idle", {4, 0, 0, 0, 63}, 3);
    // Off a clock edge the host first waits for the next one, the rest of a clock.
    far_lt far_edge("far_edge", {4, 0, 0, 0, 63}, 3, ns), near_edge("near_edge", {4, 0, 0, 0, 62}, 3, ns);
    far_lt one_byte("one_byte", {4, 0, 99, 0, 191}, 1), no_byte("no_byte", {4, 0, 99, 1, 254}, 0);
    long_half_lt half_small("half_small", 4, ns);
    long_half_lt half_below("half_below", (1u << 28) - 1, ns);
    long_half_lt half_wrap("half_wrap", 1u << 28, ns);
    long_half_lt half_max("half_max", 0xFFFFFFFFu, ns);
    // The boundary of one byte's time: 16 x half clocks of c ticks fit 2^64 - 1 or do not.
    const spi_host_timing widest{0xFFFFFFFFu, 0, 0, 0, 0};
    const std::uint64_t max_clock = ~std::uint64_t(0) / (16u * std::uint64_t(0xFFFFFFFFu));
    const bool widest_ok = !timing_refused("w0", sc_time::from_value(max_clock), widest);
    const bool widest_refused = timing_refused("w1", sc_time::from_value(max_clock + 1), widest);
    std::vector<bool> gap_refused; // each other duration, at 2^64 ticks and one clock less
    const sc_time big = sc_time::from_value(std::uint64_t(1) << 40);
    for (const std::uint32_t clocks : {std::uint32_t(1) << 24, (std::uint32_t(1) << 24) - 1}) {
        const std::string tag = std::to_string(clocks);
        gap_refused.push_back(timing_refused(("s" + tag).c_str(), big, {4, clocks, 0, 0, 0}));
        gap_refused.push_back(timing_refused(("g" + tag).c_str(), big, {4, 0, clocks, 0, 0}));
        gap_refused.push_back(timing_refused(("h" + tag).c_str(), big, {4, 0, 0, clocks, 0}));
        gap_refused.push_back(timing_refused(("i" + tag).c_str(), big, {4, 0, 0, 0, clocks}));
    }
    const bool ut_any = !timing_refused("u0", SC_ZERO_TIME, {0xFFFFFFFFu, ~0u, ~0u, ~0u, ~0u});
    const bool zero_half = timing_refused("z0", T, {0, 4, 4, 4, 4});
    sc_start(sc_time(150, SC_SEC)); // half_max: two bytes of 68.7 s each

    // The 41-byte program as words, least-significant byte first, the last padded with zeros.
    const words_t want41 = {0x362F2821, 0x524B443D, 0x6E676059, 0x8A837C75, 0xA69F9891,
                            0xC2BBB4AD, 0xDED7D0C9, 0xFAF3ECE5, 0x160F0801, 0x322B241D,
                            0x00000039, 0x00000000};

    add_case("Section 6 steps 2 and 3, BOOT-04, MEM-02 at UT: the host checks READ_ID, loads a "
             "program from word 0 and reads it back byte for byte, in mode 0 though set to mode 1 "
             "(SPIS-06)", [&] {
        CHECK(lut.small.id_ok && !lut.small.too_large);
        CHECK_EQ(lut.small.words, 11u);
        CHECK_EQ(lut.small.mismatches, 0u);
        CHECK(lut.small.ok());
        CHECK(lut.after_small == want41);
        CHECK(lut.full.ok());
        CHECK_EQ(lut.full.words, 256u); // D1: 1 KB is exactly the 256 words an index reaches
        for (std::uint8_t k : {0, 1, 128, 255}) {
            const auto b = image(1024);
            CHECK_EQ(lut.port.word(k), std::uint32_t(b[4 * k]) | std::uint32_t(b[4 * k + 1]) << 8 |
                                           std::uint32_t(b[4 * k + 2]) << 16 |
                                           std::uint32_t(b[4 * k + 3]) << 24);
        }
        CHECK_EQ(lut.port.writes, 11u + 256u);
        CHECK(lut.faults.empty());
    });
    add_case("BOOT-03, D1: an image larger than the instruction memory is refused before any byte "
             "is sent, since the index would wrap onto the program's start", [&] {
        CHECK(lut.large.too_large && !lut.large.ok());
        CHECK_EQ(lut.large.words, 0u);
        CHECK_EQ(lut.after_large_transactions, 0u);
        CHECK_EQ(lut.host.transactions(), 6u); // READ_ID, WRITE_IMEM, READ_IMEM, twice
        CHECK_EQ(lut.host.words_loaded(), 267u);
        CHECK_EQ(lut.host.readback_mismatches(), 0u);
    });
    add_case("Section 6 steps 2 and 3 at LT: the host starts on the next clock edge and each "
             "transaction takes 4 + 68 x bytes + 4 clocks; the words reach the instruction memory "
             "unchanged", [&] {
        CHECK(llt.rep.ok());
        CHECK_EQ(llt.rep.words, 11u);
        // READ_ID 6 bytes, WRITE_IMEM 2 + 44, READ_IMEM 3 + 44: setup 4, 64 clocks a byte at
        // clk / 8, a gap of 4 between bytes, hold 4 and idle 4.
        CHECK(llt.ended == at_edge(3 + (68 * 6 + 8) + (68 * 46 + 8) + (68 * 47 + 8)));
        CHECK(llt.imem_after == want41);
        CHECK_EQ(llt.port.writes, 11u);
        CHECK_EQ(llt.spis->deviations().size(), 3u);
        CHECK(fired(*llt.spis, "PROVISIONAL-SPI-SLAVE-CAPTURE-AND-PIN-ORDER"));
        CHECK(fired(*llt.spis, "PROVISIONAL-SPI-SLAVE-HOST-WROTE-MAILBOX-ONLY"));
        CHECK(fired(*llt.spis, "LT-SPI-SLAVE-ANSWER-AT-START"));
        CHECK(!fired(*llt.spis, "LT-SPI-SLAVE-LATE-SNAP"));
        CHECK(llt.faults.empty());
    });
    add_case("Section 6 table, MEM-02: without boot_hold the words are ignored and the read-back "
             "differs in every word; the host's own mode returns after a load", [&] {
        CHECK(unheld.unheld.id_ok);
        CHECK_EQ(unheld.unheld.words, 3u);
        CHECK_EQ(unheld.unheld.mismatches, 3u);
        CHECK(!unheld.unheld.ok());
        CHECK_EQ(unheld.word0, 0u);
        CHECK(unheld.held.ok());
        CHECK(unheld.mode1 == words_t{0xCAFEF00D});
        CHECK_EQ(unheld.host.readback_mismatches(), 3u);
        CHECK(unheld.faults.empty());
    });
    add_case("Section 6 READ_ID: a device that does not answer KSOC receives no program", [&] {
        CHECK(!stranger.rep.id_ok && !stranger.rep.ok());
        CHECK_EQ(stranger.rep.words, 0u);
        CHECK_EQ(stranger.host.transactions(), 1u);
        CHECK_EQ(stranger.host.bytes_sent(), 6u);
        CHECK_EQ(stranger.loop.bytes(), 6u);
    });
    add_case("SPIS-01, SPIS-05, section 6 step 2: each frame carries the host's mode as CFG "
             "encodes it (bit 1 CPOL, bit 0 CPHA), its clock and clk / 8; a load is in mode 0 and "
             "the host's mode returns after it", [&] {
        CHECK_EQ(frames.dev.frames.size(), 4u + 6u + 1u);
        const auto& f = frames.dev.frames;
        for (std::size_t k = 0; k < f.size(); ++k) {
            const unsigned want = k < 4 ? unsigned(k) : k < 10 ? 0u : 2u;
            CHECK_EQ(unsigned(f[k].cpol) << 1 | unsigned(f[k].cpha), want);
            CHECK_EQ(f[k].half, 4u);
            CHECK(f[k].clock == T);
            CHECK(f[k].duration == T * 64.0);
        }
        CHECK_EQ(unsigned(f[0].mosi), 0x5Au);
        CHECK_EQ(unsigned(f[4].mosi), 0x9Fu); // READ_ID
    });
    add_case("SPIS-01: the time a frame claims is the time the host spends on it, at clk / 8, on "
             "both sides of 16 x half = 2^32 clocks and at the longest half period", [&] {
        CHECK(half_small.true_times(4));
        CHECK(half_below.true_times((1u << 28) - 1));
        CHECK(half_wrap.true_times(1u << 28));
        CHECK(half_wrap.dev.starts[1] - half_wrap.dev.starts[0] == sc_time(4294967296.0, SC_NS));
        CHECK(half_max.true_times(0xFFFFFFFFu));
        CHECK_EQ(half_wrap.dev.selects.size(), 2u);
    });
    add_case("A timing whose byte, setup, gap, hold or idle simulated time cannot hold is refused "
             "when the host is built, at the first value that does not fit; at UT no time passes "
             "and any timing is accepted", [&] {
        CHECK(widest_ok);
        CHECK(widest_refused);
        CHECK(gap_refused ==
              (std::vector<bool>{true, true, true, true, false, false, false, false}));
        CHECK(ut_any);
        CHECK(zero_half);
    });
    add_case("A transaction that would end past the last simulated time is refused before "
             "spis_cs_n falls; one that fits is sent", [&] {
        for (const auto* f : {&far_bytes, &far_setup, &far_gap, &far_hold, &far_idle, &far_edge})
            CHECK(f->refused_unsent());
        for (const auto* f : {&near_bytes, &near_setup, &near_gap, &near_hold, &near_idle})
            CHECK(f->under_way());
        CHECK(!near_edge.refused); // still waiting for its first clock edge
        CHECK(one_byte.under_way() && no_byte.under_way()); // a gap is only between bytes
    });
    auto check_mbox = [&](const mbox_result& r) {
        CHECK_EQ(r.read.size(), 4u);
        for (unsigned m = 0; m < r.read.size(); ++m) {
            const unsigned mode = mode_order[m];
            CHECK(r.id[m] == spi_boot_host::kalam_id);
            for (unsigned k = 0; k < 16; ++k) CHECK_EQ(r.read[m][k], mword(mode, k));
            CHECK(r.wrap[m] ==
                  words_t({0xA0A0A0A0u + mode, 0xB0B0B0B0u + mode, 0xC0C0C0C0u + mode}));
        }
    };
    add_case("SPIS-01, SPIS-04, SPIS-05 at LT: WRITE_MBOX and READ_MBOX in each of the 4 modes at "
             "clk / 8, wrapping 15 to 0; the host's gap leaves no byte started before the slave "
             "set it", [&] {
        check_mbox(mlt.out);
        CHECK(!fired(*mlt.spis, "LT-SPI-SLAVE-LATE-SNAP"));
        CHECK(!fired(*mlt.spis, "SPI-SLAVE-CLOCK-LEVEL-LATE"));
        CHECK(mlt.faults.empty());
        CHECK_EQ(mlt.host.transactions(), 16u); // a mode: READ_ID, WRITE_MBOX twice, READ_MBOX
    });
    add_case("Contract 3 cross-rung equivalence: the same mailbox script gives the same words at "
             "UT as at LT", [&] {
        check_mbox(mut.out);
        CHECK(mut.out.read == mlt.out.read);
        CHECK(mut.out.wrap == mlt.out.wrap);
        CHECK(mut.faults.empty());
    });
    return run_all(argc > 1 ? argv[1] : "");
}
