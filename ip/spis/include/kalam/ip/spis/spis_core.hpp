// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spis_core.hpp
// Created     : 2026-12-01
// Description : SPI slave functional core.
// =============================================================================
// SPI slave functional core. Spec v1.2.1 section 6 (boot sequence, SPI slave command set, BOOT-01 to
// BOOT-05, MEM-02), section 8 (SPI slave table, SPIS-01 to SPIS-07), TOP-03, section 3, RST-01 to
// RST-03. One implementation shared by the UT and LT views; it knows no time, CPU, address or
// neighbour. The instruction memory is reached through an abstract reader and two output records.
//
// The core works on the clock. Its inputs are the external host's spis_sclk, spis_mosi and
// spis_cs_n drive. Each passes a 2-flop synchroniser (TOP-03); SCLK and CS have a third flop for
// edge detection. On each edge the core makes that edge's core register write, then acts on at
// most one SPI event, in the order CS fall, CS rise, SCLK edge, then shifts the synchronisers.
//
// SPIS-09: the slave acts on an SPI pin's change 3 rising edges after it. Two points it
// does not name (the edge that captures a word to send, and two pins' changes on one edge) follow the
// reference RTL (kit v1.3.0, rtl_ref/p2_spis/spis.sv) provisionally
// (PROVISIONAL-SPI-SLAVE-CAPTURE-AND-PIN-ORDER); see the datasheet. A third point: only a mailbox word
// sets HOST_WROTE, as the section 8 register table says, although SPIS-09 can be read to include an
// instruction memory word (PROVISIONAL-SPI-SLAVE-HOST-WROTE-MAILBOX-ONLY).
#pragma once
#include <kalam/ip/engine.hpp>
#include <kalam/regs/bank.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace kalam::ip::spis {

// The input ports, as the views name them.
inline constexpr std::uint32_t in_port_sclk = 0; // spis_sclk
inline constexpr std::uint32_t in_port_mosi = 1; // spis_mosi
inline constexpr std::uint32_t in_port_cs_n = 2; // spis_cs_n, active low
// The boot port's output records (MEM-02). A word write is two records on the same edge: its
// index, then the word.
inline constexpr std::uint32_t out_port_imem_index = 0;
inline constexpr std::uint32_t out_port_imem_word = 1;

// Section 8: 16 mailbox words.
inline constexpr unsigned mailbox_words = 16;
// The longest transaction the slave serves, in bytes: the range of the reference RTL's byte
// counter. The Spec sets no limit (the datasheet's Open items).
inline constexpr std::uint16_t max_transaction = 0xFFFF;

// Section 6 command bytes.
namespace command {
inline constexpr std::uint8_t write_imem = 0x02;
inline constexpr std::uint8_t read_imem = 0x03;
inline constexpr std::uint8_t write_mbox = 0x10;
inline constexpr std::uint8_t read_mbox = 0x11;
inline constexpr std::uint8_t read_id = 0x9F;
} // namespace command

// The IMEM word READ_IMEM captures on `edge`: the memory as it is before that edge's write. The
// views implement it over the boot port. `imem_word` is the capture, and reports a word it cannot
// read; `peek_word` is the same read for a prediction, and reports nothing (0 if unreadable).
class imem_reader {
public:
    virtual std::uint32_t imem_word(std::uint8_t index, std::uint64_t edge) const = 0;
    virtual std::uint32_t peek_word(std::uint8_t index) const = 0;

protected:
    ~imem_reader() = default;
};

// Host commands outside what the Spec defines. The slave ignores the rest of such a transaction:
// it writes nothing and sends 0 until spis_cs_n rises. It reports each once, on the edge that
// receives the byte that shows it. The views turn the report into a fault.
class host_monitor {
public:
    // WRITE_MBOX or READ_MBOX named a register above 15 (section 6, section 8).
    virtual void mailbox_index_undefined(std::uint8_t command, std::uint8_t index,
                                         std::uint64_t edge) = 0;
    // Byte max_transaction + 1 of a transaction arrived.
    virtual void transaction_overlong(std::uint8_t command, std::uint64_t edge) = 0;

protected:
    ~host_monitor() = default;
};

// The external host's drive on the three pins.
struct pins {
    bool sclk = false, mosi = false, cs_n = true;
    bool operator==(const pins& o) const {
        return sclk == o.sclk && mosi == o.mosi && cs_n == o.cs_n;
    }
};

// Every flop of the SPI logic except the registers, at its reset value (RST-01). The CS
// synchroniser resets to 1 (not selected), the others to 0.
struct bus_state {
    bool s1 = false, s2 = false, s3 = false; // SCLK: synchroniser, then edge-detect flop
    bool m1 = false, m2 = false;             // MOSI: synchroniser
    bool c1 = true, c2 = true, c3 = true;    // CS: synchroniser, then edge-detect flop
    bool active = false;      // selected; drives spis_miso_oe (SPIS-02)
    bool miso = false;        // the spis_miso flop (SPIS-02)
    std::uint8_t mode = 0;    // the SPI mode latched at the select: [0] CPHA, [1] CPOL
    std::uint8_t bitcnt = 0;  // bits of the current byte received, 0 to 7
    std::uint8_t rx = 0;      // the byte being received
    std::uint8_t tx = 0;      // the byte being sent; MISO is its bit 7
    std::uint8_t txn = 0;     // the byte to send next
    std::uint16_t nbyte = 0;  // bytes completed in this transaction, up to max_transaction
    bool bad_index = false;   // a mailbox register above 15: ignored until spis_cs_n rises
    bool overlong = false;    // past max_transaction bytes: ignored until spis_cs_n rises
    std::uint8_t cmd = 0;     // byte 0 of the transaction
    std::uint8_t index = 0;   // IMEM word index or mailbox register
    std::uint32_t acc = 0;    // the word being assembled from received bytes
    std::uint32_t snap = 0;   // the word being sent, captured before its first byte
    // No pin changes on an edge where the pins are at these levels: every synchroniser flop
    // already holds them, so no event can happen.
    bool settled(const pins& p) const {
        return s1 == p.sclk && s2 == p.sclk && s3 == p.sclk && m1 == p.mosi && m2 == p.mosi &&
               c1 == p.cs_n && c2 == p.cs_n && c3 == p.cs_n;
    }
};

// MBOX0 to MBOX15 and CFG as the SPI logic sees them on one edge: after that edge's core write.
struct reg_file {
    std::array<std::uint32_t, mailbox_words> mbox{};
    std::uint8_t cfg = 0;
};

// What one edge did.
struct edge_events {
    bool selected = false, deselected = false;
    bool mode_forced = false;     // SPIS-06: selected under boot_hold with CFG not mode 0
    bool discarded_word = false;  // BOOT-02: deselected with a write word incomplete
    bool byte_done = false;       // a byte received
    std::uint8_t byte = 0;
    bool command = false;         // the byte was byte 0
    bool unknown_command = false; // BOOT-01
    bool undefined_index = false; // the byte named a mailbox register above 15
    bool overlong = false;        // the byte was byte max_transaction + 1
    bool imem_write = false;      // MEM-02: a WRITE_IMEM word, written (boot_hold = 1)
    bool imem_ignored = false;    // a WRITE_IMEM word received with boot_hold = 0
    std::uint8_t imem_index = 0;
    std::uint32_t imem_word = 0;
    bool mbox_write = false;      // a WRITE_MBOX word, written to reg.mbox[mbox_index]
    std::uint8_t mbox_index = 0;
    std::uint32_t mbox_word = 0;
    bool imem_read = false, mbox_read = false; // a word captured to send
    bool loaded = false;          // the byte to send next was set (on every byte received)
    std::uint8_t loaded_byte = 0;
    bool loaded_mailbox = false;  // that byte is part of a mailbox word
};

// One clock edge of the SPI logic: one SPI event, then the synchronisers. `in` is the host's drive
// in the cycle before the edge; `boot_hold` is the synchronised boot_hold the edge uses; `regs` is
// the register file after this edge's core write, and receives the host's mailbox write. `imem`
// may be null only if no READ_IMEM word is captured under boot_hold on this edge.
edge_events bus_edge(bus_state& s, const pins& in, bool boot_hold, reg_file& regs,
                     const imem_reader* imem, std::uint64_t edge);

// The host's drive for one byte, as spi_frame describes it (kalam/ip/spim/spi_bus.hpp).
struct line_drive {
    std::uint64_t edge; // the host holds `level` in cycle `edge` and after
    pins level;
};
struct schedule {
    std::vector<line_drive> drives;     // every change, in edge order
    std::vector<std::uint64_t> samples; // the cycle whose MISO each of the 8 samples reads, in
                                        // wire order
    std::uint64_t end = 0;              // the 16th SCLK toggle: the transfer is complete
};
// The drive of a byte that starts on edge `first`, with the pins at `before` and SCLK already at
// its CPOL level. `half` is clocks per SCLK half period, at least 1.
schedule master_schedule(std::uint8_t mosi, bool cpol, bool cpha, std::uint32_t half,
                         std::uint64_t first, const pins& before);

// What the core counted; read by the views' statistics.
struct counts {
    std::uint64_t selections = 0, deselections = 0; // CS edges the slave acted on
    std::uint64_t bytes_received = 0;
    std::uint64_t write_imem = 0, read_imem = 0, write_mbox = 0, read_mbox = 0, read_id = 0;
    std::uint64_t unknown_commands = 0;     // BOOT-01
    std::uint64_t undefined_indexes = 0;    // mailbox commands naming a register above 15
    std::uint64_t overlong_transactions = 0; // transactions past max_transaction bytes
    std::uint64_t imem_words_written = 0;   // MEM-02
    std::uint64_t imem_words_ignored = 0;   // WRITE_IMEM words with boot_hold = 0
    std::uint64_t imem_words_read = 0;      // READ_IMEM words captured
    std::uint64_t mbox_words_written = 0;   // WRITE_MBOX words
    std::uint64_t mbox_words_read = 0;      // READ_MBOX words captured
    std::uint64_t discarded_words = 0;      // BOOT-02
    std::uint64_t mode_forced = 0;          // SPIS-06
    std::uint64_t host_write_wins = 0;      // SPIS-03: a same-edge core write lost
    std::uint64_t host_wrote_set_wins = 0;  // SPIS-07: a same-edge clear lost
};

class core final : public register_core {
public:
    // A byte set to send next, with the edge it was set on; `mailbox` when it is part of a
    // mailbox word, the only bytes a core access can change.
    struct load {
        std::uint64_t edge;
        std::uint8_t byte;
        bool mailbox;
    };
    // The slave's MISO after each requested cycle (0 while it does not drive), the bytes set on
    // the way, and the edges on which a WRITE_IMEM word completes (written or ignored).
    struct prediction {
        std::vector<bool> miso;
        std::vector<load> loads;
        std::vector<std::uint64_t> words;
    };

    // `desc` is the instance's generated bank descriptor; it outlives the core.
    explicit core(const regs::bank_desc& desc);
    core(const core&) = delete;
    core& operator=(const core&) = delete;
    // The reader READ_IMEM uses; it outlives the core. Required before a READ_IMEM word is
    // captured under boot_hold.
    void connect_imem(const imem_reader& r) { imem_ = &r; }
    // Who hears of undefined host commands; it outlives the core. Without one the core only counts
    // them.
    void connect_monitor(host_monitor& m) { monitor_ = &m; }

    // bank_hooks
    regs::read_result computed_value(regs::reg_id) const override;
    regs::read_receipt make_receipt(regs::reg_id, std::uint64_t epoch,
                                    std::uint64_t edge) const override;
    regs::status admit_write(const regs::write_plan&) const override;

    // register_core and clocked_core
    regs::bank& registers() override { return bank_; }
    const regs::bank& registers() const override { return bank_; }
    std::size_t input_count() const override { return 3; }
    void step(const edge_input&, output_sink&) override;
    void advance_idle(std::uint64_t n, const ctrl_state&, const std::uint32_t* inputs) override;
    void hold_reset(std::uint64_t n) override { edge_ += n; }
    // The boot port's records are the only device-visible output. The pins of the edges ahead are
    // not known here, so from the point where a run of edges with constant pins could complete a
    // WRITE_IMEM word (six bits of its fourth byte received), every edge is a possible output
    // edge.
    std::optional<std::uint64_t> next_output_edge(std::uint64_t applied) const override;
    void power_on(output_sink&) override {}

    // What the slave would drive on MISO after each cycle in `cycles` if the host drove `drives`
    // from `now` on and the core made no access. A copy of the SPI logic runs from the state after
    // edge `from` (the last applied edge) until the last drive has passed the synchroniser; the
    // core does not change. Each edge uses the reset and boot_hold `controls` has published for
    // it; past the published range, or with no controls, they are taken to stay as they are.
    // Cycles at or before `from` read the current drive. Before the first reset edge the slave
    // drives nothing.
    prediction predict(std::uint64_t from, pins now, const std::vector<line_drive>& drives,
                       const std::vector<std::uint64_t>& cycles,
                       const control_frame* controls = nullptr) const;

    // Observation for views, tests and statistics. Valid only after the first reset edge.
    bool ready() const { return valid_; }
    const bus_state& bus_logic() const { return bus_; }
    bool miso_oe() const { return bus_.active; } // SPIS-02
    const counts& counted() const { return counts_; }
    // The most recent bytes set to send (at most 64), oldest first.
    const std::deque<load>& loads() const { return loads_; }
    // What the host saw on MISO in `cycle`, an applied edge's: 0 while the slave did not drive it
    // (SPIS-02). Nothing when `cycle` is older than the last 64 level changes.
    std::optional<bool> miso_in(std::uint64_t cycle) const;

private:
    regs::bank bank_;
    const imem_reader* imem_ = nullptr;
    host_monitor* monitor_ = nullptr;
    bool valid_ = false; // false until the first reset edge
    bus_state bus_;
    bool boot_hold_ = false; // the synchronised boot_hold of the last applied edge
    std::uint64_t edge_ = 0; // the last edge applied
    counts counts_;
    std::deque<load> loads_;
    struct level_change {
        std::uint64_t edge;
        bool level;
    };
    std::deque<level_change> miso_; // the last 64 changes of MISO as the host sees it, from 0
    bool miso_forgotten_ = false;   // older changes were dropped

    reg_file file() const;
    reg_file reset_file() const; // RST-03
    void run_edge(const regs::write_plan*, const pins&, output_sink*);
    void record_miso();
};

} // namespace kalam::ip::spis
