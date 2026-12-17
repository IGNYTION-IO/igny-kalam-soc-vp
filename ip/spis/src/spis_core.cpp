// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spis_core.cpp
// Created     : 2026-12-01
// Description : SPI slave functional core.
// =============================================================================
// SPI slave functional core. Spec v1.2.1: boot sequence and SPI slave command set (section 6),
// BOOT-01 to BOOT-05, MEM-02, SPI slave table (section 8), SPIS-01 to SPIS-07, SPIS-09,
// TOP-03, section 3 access rules, RST-01 to RST-03.
#include <kalam/ip/spis/spis_core.hpp>
#include <kalam/regs/generated/ids.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

namespace kalam::ip::spis {

namespace ids = kalam::regs::spis;
using regs::access;
using regs::read_effect;
using regs::write_effect;

// ---- SPI logic ------------------------------------------------------------------------------

namespace {
bool is_write_command(std::uint8_t c) { return c == command::write_imem || c == command::write_mbox; }

bool is_known_command(std::uint8_t c) {
    return c == command::write_imem || c == command::read_imem || c == command::write_mbox ||
           c == command::read_mbox || c == command::read_id;
}

// READ_ID answers "KSOC" in bytes 2 to 5 (section 6).
std::uint8_t id_byte(std::uint16_t m) {
    switch (m) {
    case 2: return 0x4B;
    case 3: return 0x53;
    case 4: return 0x4F;
    case 5: return 0x43;
    default: return 0x00;
    }
}
} // namespace

edge_events bus_edge(bus_state& s, const pins& in, bool boot_hold, reg_file& regs,
                     const imem_reader* imem, std::uint64_t edge) {
    edge_events ev;
    // Every term below is computed from the flops before this edge.
    const bus_state b = s;
    const bool cs_fall = b.c3 && !b.c2;
    const bool cs_rise = !b.c3 && b.c2;
    const bool sclk_rise = !b.s3 && b.s2;
    const bool sclk_fall = b.s3 && !b.s2;

    bool byte_done = false;
    std::uint8_t byte = 0;
    if (cs_fall) {
        // A transaction starts. SPIS-05, SPIS-09: the mode is CFG as it is on this edge, a core write
        // on this edge included. SPIS-06: mode 0 while boot_hold = 1, CFG unchanged.
        ev.selected = true;
        ev.mode_forced = boot_hold && (regs.cfg & 0x3u) != 0;
        s.active = true;
        s.mode = boot_hold ? 0 : std::uint8_t(regs.cfg & 0x3u);
        s.bitcnt = 0;
        s.nbyte = 0;
        s.bad_index = false;
        s.overlong = false;
        s.rx = 0;
        s.cmd = 0;
        s.txn = 0;
        s.miso = false;
        // BOOT-05: MISO is 0 through the command byte. In CPHA = 0 the command byte's shift edges
        // shift the byte being sent, so it starts empty (the reference RTL keeps the
        // byte it had set to send next; see the datasheet).
        s.tx = 0;
    } else if (cs_rise) {
        // The transaction ends. BOOT-02: a write word not yet complete is never applied.
        ev.deselected = true;
        // A transaction the slave refused has no word to cut short.
        ev.discarded_word = b.active && is_write_command(b.cmd) && b.nbyte >= 2 &&
                            !b.bad_index && !b.overlong &&
                            (((b.nbyte - 2u) & 3u) != 0 || b.bitcnt != 0);
        s.active = false;
        s.miso = false; // SPIS-09
    } else if (b.active && (sclk_rise || sclk_fall)) {
        // SPIS-01: the four modes. The leading edge is the first edge of a pulse.
        const bool cpha = (b.mode & 0x1u) != 0, cpol = (b.mode & 0x2u) != 0;
        const bool leading = cpol ? sclk_fall : sclk_rise;
        const bool sample = cpha ? !leading : leading;
        if (sample) {
            byte = std::uint8_t((b.rx << 1) | (b.m2 ? 1u : 0u)); // MSB first
            s.rx = byte;
            if (b.bitcnt == 7) {
                s.bitcnt = 0;
                byte_done = true;
            } else {
                s.bitcnt = std::uint8_t(b.bitcnt + 1u);
            }
        } else {
            // A shift edge: the next byte's bit 7 before its first sample, or the next bit.
            s.tx = b.bitcnt == 0 ? b.txn : std::uint8_t(b.tx << 1);
            s.miso = (s.tx & 0x80u) != 0; // SPIS-02: from a flop
        }
    }

    if (byte_done) {
        ev.byte_done = true;
        ev.byte = byte;
        const std::uint16_t n = b.nbyte; // the byte just completed, 0 = the command
        if (n == 0) {
            s.cmd = byte;
            ev.command = true;
            ev.unknown_command = !is_known_command(byte); // BOOT-01: ignored until CS rises
        }
        const std::uint8_t cmd = s.cmd;
        if (n == 1 && byte >= mailbox_words &&
            (cmd == command::write_mbox || cmd == command::read_mbox)) {
            // Sections 6 and 8 name registers 0 to 15 only. Refused rather than taken mod 16, which
            // would overwrite or show a register the host did not name.
            s.bad_index = true;
            ev.undefined_index = true;
        }
        if (n == max_transaction && !b.overlong) {
            // Byte max_transaction + 1. Past the byte counter's range the position of a byte in its
            // word is unknown, so nothing more is stored.
            s.overlong = true;
            ev.overlong = true;
        }
        const bool ignored = s.bad_index || s.overlong;
        const unsigned k = (n - 2u) & 3u; // byte of the word a write command is receiving
        if (!ignored) switch (cmd) {
        case command::write_imem:
            if (n == 1) {
                s.index = byte;
                s.acc = 0;
            } else if (n >= 2) {
                // Data words are sent least-significant byte first.
                const std::uint32_t acc = b.acc | (std::uint32_t(byte) << (8 * k));
                if (k == 3) {
                    // A whole word. MEM-02: written only while boot_hold = 1. The index wraps in 8
                    // bits (BOOT-03: the boot port wraps it within the memory).
                    ev.imem_index = b.index;
                    ev.imem_word = acc;
                    if (boot_hold) ev.imem_write = true;
                    else ev.imem_ignored = true;
                    s.index = std::uint8_t(b.index + 1u);
                    s.acc = 0;
                } else {
                    s.acc = acc;
                }
            }
            break;
        case command::write_mbox:
            if (n == 1) {
                s.index = byte;
                s.acc = 0;
            } else if (n >= 2) {
                const std::uint32_t acc = b.acc | (std::uint32_t(byte) << (8 * k));
                if (k == 3) {
                    // Written after the core's write on this edge, so the host wins (SPIS-03).
                    ev.mbox_write = true;
                    ev.mbox_index = b.index & 0xFu;
                    ev.mbox_word = acc;
                    regs.mbox[ev.mbox_index] = acc;
                    s.index = std::uint8_t((b.index + 1u) & 0xFu); // wraps 15 -> 0
                    s.acc = 0;
                } else {
                    s.acc = acc;
                }
            }
            break;
        case command::read_imem:
            if (n == 1) s.index = byte;
            break;
        case command::read_mbox:
            if (n == 1) s.index = byte;
            break;
        default: break;
        }
        s.nbyte = b.nbyte == max_transaction ? b.nbyte : std::uint16_t(b.nbyte + 1u);

        // The byte MISO sends next: byte number m of the transaction, from 0. BOOT-05: the command,
        // index and dummy bytes send 0; read data starts at byte 3. A refused transaction sends 0,
        // as does every byte past max_transaction, the first of them included.
        const std::uint16_t m = s.nbyte;
        const bool silent = ignored || m >= max_transaction;
        std::uint8_t next = 0;
        if (!silent && (cmd == command::read_imem || cmd == command::read_mbox)) {
            if (m >= 3) {
                const std::uint16_t d = std::uint16_t(m - 3u); // data byte number
                if ((d & 3u) == 0) {
                    // The first byte of a word: capture the whole word.
                    if (cmd == command::read_imem) {
                        // The word whose first byte is next (16-bit arithmetic, as the RTL).
                        const std::uint8_t at = std::uint8_t(
                            b.index + (std::uint16_t(b.nbyte + 1u - 3u) >> 2));
                        if (boot_hold) {
                            if (!imem) throw std::logic_error("READ_IMEM with no IMEM reader");
                            s.snap = imem->imem_word(at, edge);
                        } else {
                            s.snap = 0; // section 6: READ_IMEM returns 0 unless boot_hold = 1
                        }
                        ev.imem_read = true;
                    } else {
                        // A core write on this edge is seen (the mailbox after the core write).
                        s.snap = regs.mbox[(s.index + (d >> 2)) & 0xFu]; // wraps 15 -> 0
                        ev.mbox_read = true;
                    }
                }
                next = std::uint8_t(s.snap >> (8 * (d & 3u)));
            }
        } else if (!silent && cmd == command::read_id) {
            next = id_byte(m);
        }
        s.txn = next;
        ev.loaded = true;
        ev.loaded_byte = next;
        ev.loaded_mailbox = cmd == command::read_mbox && m >= 3 && !silent;
    }

    // TOP-03: 2-flop synchronisers, plus the edge-detect flop for SCLK and CS.
    s.s3 = b.s2;
    s.s2 = b.s1;
    s.s1 = in.sclk;
    s.m2 = b.m1;
    s.m1 = in.mosi;
    s.c3 = b.c2;
    s.c2 = b.c1;
    s.c1 = in.cs_n;
    return ev;
}

// ---- the host's drive -----------------------------------------------------------------------

schedule master_schedule(std::uint8_t mosi, bool cpol, bool cpha, std::uint32_t half,
                         std::uint64_t first, const pins& before) {
    if (half == 0) throw std::invalid_argument("a half period is at least one clock");
    schedule out;
    pins p = before;
    p.sclk = cpol;
    auto drive = [&](std::uint64_t edge, bool sclk, bool m) {
        if (sclk == p.sclk && m == p.mosi) return;
        p.sclk = sclk;
        p.mosi = m;
        out.drives.push_back({edge, p});
    };
    auto bit = [mosi](unsigned i) { return ((mosi >> (7 - i)) & 1u) != 0; }; // wire order
    if (!cpha) drive(first, p.sclk, bit(0)); // the first bit before the first edge
    for (unsigned j = 1; j <= 16; ++j) {
        const std::uint64_t e = first + std::uint64_t(j) * half;
        const bool leading = (j & 1u) != 0;
        const unsigned b = (j - 1) / 2; // the bit this pulse carries
        bool m = p.mosi;
        if (!cpha && !leading && b != 7) m = bit(b + 1); // CPHA 0: change on trailing edges
        if (cpha && leading) m = bit(b);                 // CPHA 1: change on leading edges
        drive(e, !p.sclk, m);
        // The master samples on the other edge kind, reading the cycle before the toggle.
        if (leading != cpha) out.samples.push_back(e - 1);
    }
    out.end = first + 16u * std::uint64_t(half);
    return out;
}

// ---- core -----------------------------------------------------------------------------------

namespace {
bool is(const regs::reg_desc& r, std::uint32_t offset, access mode, write_effect w) {
    return r.offset == offset && r.mode == mode && r.on_write == w && r.on_read == read_effect::none;
}
} // namespace

core::core(const regs::bank_desc& desc) : bank_(desc, *this) {
    if (std::strcmp(desc.ip, "spi_slave") != 0) throw std::invalid_argument("not an SPI slave bank");
    if (desc.count != mailbox_words + 2)
        throw std::invalid_argument("SPI slave bank must have eighteen registers");
    const regs::reg_desc* r = desc.registers;
    // The section 8 table, as the core implements it: anything else is another IP.
    for (regs::reg_id i = 0; i < mailbox_words; ++i)
        if (!is(r[i], 4 * i, access::rw, write_effect::assign_host_wins_same_cycle) ||
            r[i].writable_mask != 0xFFFFFFFFu || r[i].stored_mask != 0xFFFFFFFFu ||
            r[i].computed_mask != 0)
            throw std::invalid_argument("SPI slave bank differs from the section 8 table");
    const std::uint32_t mode_mask = ids::CFG_CPHA_MASK | ids::CFG_CPOL_MASK;
    if (ids::CFG_CPHA_MASK != 0x1u || ids::CFG_CPOL_MASK != 0x2u ||
        !is(r[ids::CFG], 0x40, access::rw,
            write_effect::
                assign_cfg_applied_on_next_chip_select_falling_edge_force_mode_zero_under_boot_hold) ||
        r[ids::CFG].writable_mask != mode_mask || r[ids::CFG].stored_mask != mode_mask ||
        !is(r[ids::STATUS], 0x44, access::mixed,
            write_effect::clear_host_wrote_where_one_external_write_wins_same_edge) ||
        r[ids::STATUS].stored_mask != ids::STATUS_HOST_WROTE_MASK ||
        r[ids::STATUS].w1c_mask != ids::STATUS_HOST_WROTE_MASK ||
        r[ids::STATUS].writable_mask != 0 ||
        r[ids::STATUS].computed_mask != ids::STATUS_SELECTED_MASK)
        throw std::invalid_argument("SPI slave bank differs from the section 8 table");
}

regs::read_result core::computed_value(regs::reg_id id) const {
    if (id != ids::STATUS) return {regs::status::contract, 0, false, nullptr};
    if (!valid_) return {regs::status::blocked, 0, false, "unready_or_unknown_reset"};
    // SELECTED: spis_cs_n as the synchroniser delivers it (section 8, TOP-03).
    return {regs::status::ok, bus_.c2 ? 0u : ids::STATUS_SELECTED_MASK, true, nullptr};
}

regs::read_receipt core::make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const {
    throw std::logic_error("no SPI slave register has a read side effect");
}

regs::status core::admit_write(const regs::write_plan&) const {
    return regs::status::ok; // every store is accepted; the same-edge rules apply at the edge
}

reg_file core::file() const {
    reg_file f;
    for (regs::reg_id i = 0; i < mailbox_words; ++i) {
        const auto v = bank_.peek(i);
        f.mbox[i] = v.value_valid ? v.value : 0;
    }
    const auto c = bank_.peek(ids::CFG);
    f.cfg = std::uint8_t(c.value_valid ? c.value : 0);
    return f;
}

reg_file core::reset_file() const {
    reg_file f;
    const regs::reg_desc* r = bank_.describe().registers;
    for (regs::reg_id i = 0; i < mailbox_words; ++i) f.mbox[i] = r[i].reset_value;
    f.cfg = std::uint8_t(r[ids::CFG].reset_value);
    return f;
}

void core::run_edge(const regs::write_plan* p, const pins& in, output_sink* sink) {
    // 1. The core's register write, so the SPI logic sees it: a mailbox word sent to the host
    // and the CFG a select latches include a store on the same edge.
    int core_mbox = -1;
    bool core_clear = false;
    if (p) {
        const auto& r = bank_.describe().registers[p->id];
        switch (r.on_write) {
        case write_effect::assign_host_wins_same_cycle:
            bank_.apply(*p);
            core_mbox = int(p->id);
            break;
        case write_effect::
            assign_cfg_applied_on_next_chip_select_falling_edge_force_mode_zero_under_boot_hold:
            bank_.apply(*p); // SPIS-05: the SPI logic takes it at the next select
            break;
        case write_effect::clear_host_wrote_where_one_external_write_wins_same_edge:
            bank_.apply(*p); // HOST_WROTE is W1C; SELECTED is read-only
            core_clear = (p->w1c_bits & ids::STATUS_HOST_WROTE_MASK) != 0;
            break;
        default: throw std::logic_error("unexpected SPI slave write effect");
        }
    }
    // 2. One SPI event.
    reg_file f = file();
    const edge_events ev = bus_edge(bus_, in, boot_hold_, f, imem_, edge_);
    if (ev.mbox_write) {
        // SPIS-03: the host's word lands after the core's write; SPIS-07: HOST_WROTE is set
        // after the core's clear, so set wins.
        bank_.apply_hw(regs::reg_id(ev.mbox_index), ev.mbox_word, 0xFFFFFFFFu);
        bank_.apply_hw(ids::STATUS, ids::STATUS_HOST_WROTE_MASK, ids::STATUS_HOST_WROTE_MASK);
        ++counts_.mbox_words_written;
        if (core_mbox == int(ev.mbox_index)) ++counts_.host_write_wins;
        if (core_clear) ++counts_.host_wrote_set_wins;
    }
    if (ev.imem_write) {
        // MEM-02: the boot port writes the word on this edge. HOST_WROTE is for mailbox words only
        // (section 8 register table; provisional against SPIS-09, see the datasheet).
        if (!sink)
            throw std::logic_error("a boot port write on idle edge " + std::to_string(edge_));
        sink->emit(out_port_imem_index, ev.imem_index);
        sink->emit(out_port_imem_word, ev.imem_word);
        ++counts_.imem_words_written;
    }
    counts_.imem_words_ignored += ev.imem_ignored;
    counts_.selections += ev.selected;
    counts_.deselections += ev.deselected;
    counts_.mode_forced += ev.mode_forced;
    counts_.discarded_words += ev.discarded_word;
    counts_.bytes_received += ev.byte_done;
    counts_.unknown_commands += ev.unknown_command;
    counts_.undefined_indexes += ev.undefined_index;
    counts_.overlong_transactions += ev.overlong;
    if (monitor_ && ev.undefined_index)
        monitor_->mailbox_index_undefined(bus_.cmd, ev.byte, edge_);
    if (monitor_ && ev.overlong) monitor_->transaction_overlong(bus_.cmd, edge_);
    counts_.imem_words_read += ev.imem_read;
    counts_.mbox_words_read += ev.mbox_read;
    if (ev.command) {
        switch (ev.byte) {
        case command::write_imem: ++counts_.write_imem; break;
        case command::read_imem: ++counts_.read_imem; break;
        case command::write_mbox: ++counts_.write_mbox; break;
        case command::read_mbox: ++counts_.read_mbox; break;
        case command::read_id: ++counts_.read_id; break;
        default: break;
        }
    }
    if (ev.loaded) {
        loads_.push_back({edge_, ev.loaded_byte, ev.loaded_mailbox});
        if (loads_.size() > 64) loads_.pop_front();
    }
    record_miso();
}

void core::record_miso() {
    const bool level = bus_.active && bus_.miso;
    if (level == (miso_.empty() ? false : miso_.back().level)) return;
    miso_.push_back({edge_, level});
    if (miso_.size() > 64) {
        miso_.pop_front();
        miso_forgotten_ = true;
    }
}

std::optional<bool> core::miso_in(std::uint64_t cycle) const {
    for (auto c = miso_.rbegin(); c != miso_.rend(); ++c)
        if (c->edge <= cycle) return c->level;
    if (miso_forgotten_) return std::nullopt;
    return false;
}

void core::step(const edge_input& in, output_sink& sink) {
    if (in.input_count != 3) throw std::logic_error("the SPI slave has three input ports");
    edge_ = in.edge;
    if (!in.ctrl.rst_n) {
        // RST-01, RST-03: every register and flop at its reset value, synchronisers included.
        bank_.reset();
        bus_ = bus_state{};
        boot_hold_ = in.ctrl.boot_hold;
        valid_ = true;
        record_miso();
        return;
    }
    if (!valid_) return; // before the first reset edge nothing is chip behaviour
    if (in.receipt) throw std::logic_error("read receipt for an SPI slave register");
    // RST-02: boot_hold resets and stops nothing here; it selects mode 0 at a select (SPIS-06)
    // and gates the boot port (MEM-02).
    boot_hold_ = in.ctrl.boot_hold;
    run_edge(in.plan,
             pins{in.inputs[in_port_sclk] != 0, in.inputs[in_port_mosi] != 0,
                  in.inputs[in_port_cs_n] != 0},
             &sink);
}

void core::advance_idle(std::uint64_t n, const ctrl_state& ctrl, const std::uint32_t* inputs) {
    if (!ctrl.rst_n) throw std::logic_error("advance_idle is for running edges only");
    const pins in{inputs[in_port_sclk] != 0, inputs[in_port_mosi] != 0,
                  inputs[in_port_cs_n] != 0};
    if (valid_) boot_hold_ = ctrl.boot_hold;
    for (; n > 0 && valid_; --n) {
        // Once every synchroniser flop holds the pin levels no event can happen, so the
        // remaining edges change nothing.
        if (bus_.settled(in)) break;
        ++edge_;
        run_edge(nullptr, in, nullptr);
    }
    edge_ += n;
}

std::optional<std::uint64_t> core::next_output_edge(std::uint64_t applied) const {
    // A WRITE_IMEM word completes on the sample that ends the last bit of its fourth byte. A run
    // of edges with constant pins holds at most three SPI events (the synchroniser's), of which at
    // most two are samples, so only a run that starts with six or seven bits of that byte received
    // can complete the word. From there every edge is a possible output edge.
    const bus_state& b = bus_;
    if (valid_ && b.active && b.cmd == command::write_imem && b.nbyte >= 2 &&
        ((b.nbyte - 2u) & 3u) == 3 && b.bitcnt >= 6)
        return applied + 1;
    return std::nullopt;
}

namespace {
// A prediction reads the instruction memory without reporting: its edges are not applied yet.
struct quiet_reader final : imem_reader {
    const imem_reader& r;
    explicit quiet_reader(const imem_reader& reader) : r(reader) {}
    std::uint32_t imem_word(std::uint8_t index, std::uint64_t) const override {
        return r.peek_word(index);
    }
    std::uint32_t peek_word(std::uint8_t index) const override { return r.peek_word(index); }
};
} // namespace

core::prediction core::predict(std::uint64_t from, pins now, const std::vector<line_drive>& drives,
                               const std::vector<std::uint64_t>& cycles,
                               const control_frame* controls) const {
    prediction out;
    out.miso.assign(cycles.size(), false);
    if (!valid_ || cycles.empty()) return out;
    // MISO as the host sees it: 0 while the slave does not drive it (SPIS-02).
    auto level = [](const bus_state& b) { return b.active && b.miso; };
    bus_state s = bus_;
    reg_file f = file();
    bool hold = boot_hold_;
    bool reset = controls && from > 0 && controls->published(from - 1) &&
                 !controls->at(from - 1).rst_n;
    const std::uint64_t last = *std::max_element(cycles.begin(), cycles.end());
    for (std::size_t i = 0; i < cycles.size(); ++i)
        if (cycles[i] <= from) out.miso[i] = level(s);
    std::optional<quiet_reader> quiet;
    if (imem_) quiet.emplace(*imem_);
    std::size_t next = 0; // the first drive not yet in force
    // Through the requested cycles, and on until the last drive has passed the synchroniser, so
    // a word that the last sample completes is in `words`.
    for (std::uint64_t k = from + 1;; ++k) {
        // Edge k samples the drive of cycle k - 1.
        while (next < drives.size() && drives[next].edge <= k - 1) now = drives[next++].level;
        // Edge k uses ctrl(k - 1). `same_to` is the last edge known to use the same controls.
        std::uint64_t same_to = no_cycle;
        if (controls && controls->published(k - 1)) {
            const ctrl_state c = controls->at(k - 1);
            reset = !c.rst_n;
            hold = c.boot_hold;
            const std::uint64_t through = controls->constant_through(k - 1);
            if (controls->published(through + 1)) same_to = through + 1;
        }
        if (reset) {
            // RST-01, RST-03: as step() leaves them.
            s = bus_state{};
            f = reset_file();
        }
        if (reset || s.settled(now)) {
            // Nothing changes until the next drive is sampled, on the edge after it, or the
            // controls change.
            const bool driven = next == drives.size();
            std::uint64_t until = driven ? no_cycle : drives[next].edge + 1;
            if (same_to != no_cycle) until = std::min(until, same_to + 1);
            for (std::size_t i = 0; i < cycles.size(); ++i)
                if (cycles[i] >= k && cycles[i] < until) out.miso[i] = level(s);
            if (driven && until > last) break;
            k = until - 1;
            continue;
        }
        const edge_events ev = bus_edge(s, now, hold, f, quiet ? &*quiet : nullptr, k);
        if (ev.loaded) out.loads.push_back({k, ev.loaded_byte, ev.loaded_mailbox});
        if (ev.imem_write || ev.imem_ignored) out.words.push_back(k);
        for (std::size_t i = 0; i < cycles.size(); ++i)
            if (cycles[i] == k) out.miso[i] = level(s);
    }
    return out;
}

} // namespace kalam::ip::spis
