// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spi_boot_host.hpp
// Created     : 2026-12-02
// Description : SPI boot host test device: the external SPI master of the boot sequence.
// =============================================================================
// SPI boot host test device (UT/LT, transaction level): the external SPI master of Spec v1.2.1
// section 6. It sends the SPI slave command set (WRITE_IMEM, READ_IMEM, WRITE_MBOX, READ_MBOX,
// READ_ID) over the transaction-level SPI bus (kalam/ip/spim/spi_bus.hpp), and runs boot steps 2
// and 3: load a program, then read it back and compare it byte for byte (BOOT-04). It binds to
// any SPI device; it knows no platform.
//
// The board, not this device, holds rst_n and boot_hold (section 6 steps 1 and 4): apply
// boot_hold before load() and release it after.
//
// Timing. Every byte is a full spi_frame with the host's clock timing. At LT the host runs on
// `clock`, which must be the clock of the device it drives (the Kalam-SoC SPI slave accepts no
// other), and starts each transaction on a clock edge. The gaps in spi_host_timing are this
// host's choices, not Spec values; the Spec bounds only the SCLK rate (SPIS-01, BOOT-05: up to
// clk / 8, a half period of 4 clocks or more). SPIS-08 asks a host whose slaves share one MISO line to
// keep every chip select high for at least 3 clocks between two slaves. This host has one chip
// select, so it never changes slaves; a board that gives several hosts one MISO line must see to it.
// Its default idle time, 4 clocks, is long enough. At UT no time passes and the frames carry no time.
// The calls wait, so at LT they must be made from a thread.
//
// Each duration is computed once, in kernel time ticks, and is both what a frame says and what the
// host waits. A timing with a duration that simulated time cannot hold is refused when the host is
// built; a transaction that would end past the last simulated time is refused before spis_cs_n
// falls.
#pragma once
#include <kalam/ip/spim/spi_bus.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace kalam::devices {

// The host's timing, in clocks of its clock.
struct spi_host_timing {
    std::uint32_t half = 4;  // per spis_sclk half period; 4 is clk / 8 (SPIS-01, BOOT-05)
    std::uint32_t setup = 4; // spis_cs_n falling to the first byte's start
    std::uint32_t gap = 4;   // one byte's end to the next one's start
    std::uint32_t hold = 4;  // the last byte's end to spis_cs_n rising
    std::uint32_t idle = 4;  // spis_cs_n high after a transaction, before the next may start
};

class spi_boot_host final : public sc_core::sc_module {
public:
    sc_core::sc_port<ip::spim::spi_device_if> spi{"spi"};

    // Section 6 command bytes.
    static constexpr std::uint8_t write_imem_cmd = 0x02, read_imem_cmd = 0x03;
    static constexpr std::uint8_t write_mbox_cmd = 0x10, read_mbox_cmd = 0x11;
    static constexpr std::uint8_t read_id_cmd = 0x9F;
    // READ_ID's answer, bytes 2 to 5: "KSOC".
    static constexpr std::array<std::uint8_t, 4> kalam_id{0x4B, 0x53, 0x4F, 0x43};
    // Decision D1: the instruction memory is 1 KB, the 256 words a 1-byte word index reaches.
    static constexpr std::size_t imem_bytes = 1024;

    // What load() did.
    struct load_report {
        bool id_ok = false;         // READ_ID answered "KSOC"; nothing is sent otherwise
        bool too_large = false;     // the image exceeds the instruction memory; nothing is sent
        std::size_t words = 0;      // words written
        std::size_t mismatches = 0; // words read back different (BOOT-04); 0 without a read-back
        bool ok() const { return id_ok && !too_large && mismatches == 0; }
    };

    // `clock` is zero at UT. Throws std::invalid_argument for a half period of 0 clocks or a
    // duration that simulated time cannot hold.
    spi_boot_host(sc_core::sc_module_name n, const sc_core::sc_time& clock,
                  const spi_host_timing& t = {})
        : sc_core::sc_module(n), clock_(clock), half_(t.half),
          byte_(ticks("half", 16u * std::uint64_t(t.half))), setup_(ticks("setup", t.setup)),
          gap_(ticks("gap", t.gap)), hold_(ticks("hold", t.hold)), idle_(ticks("idle", t.idle)) {
        if (half_ == 0) throw std::invalid_argument("spi_boot_host: a half period of 0 clocks");
    }

    // The SPI mode of the commands below, as CFG encodes it: bit 1 CPOL, bit 0 CPHA. load()
    // always uses mode 0 (section 6 step 2).
    void set_mode(std::uint8_t mode) {
        cpol_ = (mode & 2u) != 0;
        cpha_ = (mode & 1u) != 0;
    }

    // One transaction: spis_cs_n falls, the bytes go out, spis_cs_n rises. Returns the byte the
    // device drove on MISO during each. Throws std::overflow_error, with nothing sent, when it
    // would end past the last simulated time.
    std::vector<std::uint8_t> transaction(const std::vector<std::uint8_t>& out) {
        check_end(out.size());
        align();
        spi->chip_select(true, sc_core::SC_ZERO_TIME);
        pass(setup_);
        std::vector<std::uint8_t> in;
        in.reserve(out.size());
        for (std::size_t k = 0; k < out.size(); ++k) {
            if (k != 0) pass(gap_);
            in.push_back(spi->transfer(frame(out[k]), sc_core::SC_ZERO_TIME));
            pass(byte_);
        }
        pass(hold_);
        spi->chip_select(false, sc_core::SC_ZERO_TIME);
        pass(idle_);
        ++transactions_;
        bytes_ += out.size();
        return in;
    }

    // Section 6 command set. Words go least-significant byte first.
    void write_imem(std::uint8_t index, const std::vector<std::uint32_t>& words) {
        transaction(with_words(write_imem_cmd, index, words));
    }
    std::vector<std::uint32_t> read_imem(std::uint8_t index, std::size_t words) {
        return read(read_imem_cmd, index, words);
    }
    void write_mbox(std::uint8_t reg, const std::vector<std::uint32_t>& words) {
        transaction(with_words(write_mbox_cmd, reg, words));
    }
    std::vector<std::uint32_t> read_mbox(std::uint8_t reg, std::size_t words) {
        return read(read_mbox_cmd, reg, words);
    }
    // READ_ID: the command, one dummy byte, then the 4 bytes the device answers.
    std::array<std::uint8_t, 4> read_id() {
        const auto in = transaction({read_id_cmd, 0, 0, 0, 0, 0});
        return {in[2], in[3], in[4], in[5]};
    }

    // Boot steps 2 and 3, in mode 0: check READ_ID, write `image` from word 0 in one WRITE_IMEM
    // transaction (a last partial word padded with zero bytes), then, with `verify`, read it back
    // in one READ_IMEM transaction and count the words that differ (BOOT-04).
    load_report load(const std::vector<std::uint8_t>& image, bool verify = true) {
        load_report r;
        if (image.size() > imem_bytes) {
            r.too_large = true; // BOOT-03 would wrap it onto its own start
            return r;
        }
        const bool cpol = cpol_, cpha = cpha_;
        set_mode(0);
        r.id_ok = read_id() == kalam_id;
        if (r.id_ok && !image.empty()) {
            std::vector<std::uint32_t> words((image.size() + 3) / 4, 0);
            for (std::size_t i = 0; i < image.size(); ++i)
                words[i / 4] |= std::uint32_t(image[i]) << (8 * (i % 4));
            write_imem(0, words);
            r.words = words.size();
            words_loaded_ += words.size();
            if (verify) {
                const auto back = read_imem(0, words.size());
                for (std::size_t k = 0; k < words.size(); ++k)
                    if (back[k] != words[k]) ++r.mismatches;
                mismatches_ += r.mismatches;
            }
        }
        cpol_ = cpol;
        cpha_ = cpha;
        return r;
    }

    std::uint64_t transactions() const { return transactions_; }
    std::uint64_t bytes_sent() const { return bytes_; }
    std::uint64_t words_loaded() const { return words_loaded_; }
    std::uint64_t readback_mismatches() const { return mismatches_; }

private:
    static constexpr std::uint64_t last_tick = std::numeric_limits<std::uint64_t>::max();
    sc_core::sc_time clock_;
    std::uint32_t half_;
    std::uint64_t byte_, setup_, gap_, hold_, idle_; // durations in kernel ticks, 0 at UT
    bool cpol_ = false, cpha_ = false;
    std::uint64_t transactions_ = 0, bytes_ = 0, words_loaded_ = 0, mismatches_ = 0;

    bool timed() const { return clock_ != sc_core::SC_ZERO_TIME; }
    // The ticks of `clocks` clock periods.
    std::uint64_t ticks(const char* what, std::uint64_t clocks) const {
        const std::uint64_t p = clock_.value();
        if (p != 0 && clocks > last_tick / p)
            throw std::invalid_argument(std::string("spi_boot_host: ") + what +
                                        " is longer than simulated time can hold");
        return clocks * p;
    }
    void pass(std::uint64_t duration) {
        if (timed()) wait(sc_core::sc_time::from_value(duration));
    }
    // The wait to the next clock edge, 0 on one.
    std::uint64_t to_edge() const {
        const auto p = clock_.value(), off = sc_core::sc_time_stamp().value() % p;
        return off == 0 ? 0 : p - off;
    }
    void align() {
        if (timed() && to_edge() != 0) pass(to_edge());
    }
    // Refuse a transaction of `bytes` bytes that would end past the last simulated time.
    void check_end(std::size_t bytes) const {
        if (!timed()) return;
        std::uint64_t left = last_tick - sc_core::sc_time_stamp().value();
        auto take = [&left](std::uint64_t duration, std::uint64_t times) {
            if (duration != 0 && times > left / duration)
                throw std::overflow_error(
                    "spi_boot_host: the transaction would end past the last simulated time");
            left -= duration * times;
        };
        take(to_edge(), 1);
        take(setup_, 1);
        take(byte_, bytes);
        take(gap_, bytes == 0 ? 0 : bytes - 1);
        take(hold_, 1);
        take(idle_, 1);
    }
    ip::spim::spi_frame frame(std::uint8_t mosi) const {
        ip::spim::spi_frame f;
        f.mosi = mosi;
        f.cpol = cpol_;
        f.cpha = cpha_;
        f.half = half_;
        f.clock = clock_;
        f.duration = sc_core::sc_time::from_value(byte_);
        return f;
    }
    static std::vector<std::uint8_t> with_words(std::uint8_t cmd, std::uint8_t index,
                                                const std::vector<std::uint32_t>& words) {
        std::vector<std::uint8_t> out{cmd, index};
        for (const auto w : words)
            for (unsigned b = 0; b < 4; ++b) out.push_back(std::uint8_t(w >> (8 * b)));
        return out;
    }
    // A read command: the command, the index, one dummy byte, then 4 bytes per word.
    std::vector<std::uint32_t> read(std::uint8_t cmd, std::uint8_t index, std::size_t words) {
        std::vector<std::uint8_t> out{cmd, index, 0};
        out.resize(3 + 4 * words, 0);
        const auto in = transaction(out);
        std::vector<std::uint32_t> r(words, 0);
        for (std::size_t i = 0; i < 4 * words; ++i)
            r[i / 4] |= std::uint32_t(in[3 + i]) << (8 * (i % 4));
        return r;
    }
};

} // namespace kalam::devices
