// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2c_regs.hpp
// Created     : 2026-11-27
// Description : I2C register test device at UT and LT.
// =============================================================================
// I2C register test device (UT/LT, transaction level): 16 eight-bit registers behind a 7-bit
// address, spoken to with the external-master protocol of the Kalam-SoC I2C slave (Spec v1.2.1
// section 9): write = START, {ADDR, W}, pointer, data, ..., STOP; read = START, {ADDR, W},
// pointer, repeated START, {ADDR, R}, data, ..., NACK, STOP. The pointer auto-increments after
// each data byte. The protocol is the specified slave's; the board part differs from it only where
// a board part must: 16 registers instead of 8 (so pointer = byte mod 16, wrapping 15 -> 0), an
// address the bench chooses, no core-side bus, and an optional clock stretch in the ACK bit of
// each byte it acknowledges, for testing a master's I2CM-02. It is not the Kalam-SoC I2C slave,
// which never stretches (I2CS-03).
#pragma once
#include <kalam/ip/i2cm/i2c_bus.hpp>

#include <array>
#include <cstdint>

namespace kalam::devices {

class i2c_regs final : public sc_core::sc_module, public ip::i2cm::i2c_device_if {
public:
    static constexpr unsigned register_count = 16;
    sc_core::sc_export<ip::i2cm::i2c_device_if> i2c{"i2c"};

    // `address` is the 7-bit address; `stretch` how long the device holds SCL low in the ACK bit
    // of each byte it acknowledges, from the master's release of SCL (zero: it never stretches).
    // The bit grows by what I2CM-07 makes of it: a stretch within the master's quarter adds
    // nothing. A byte it sends is not stretched.
    i2c_regs(sc_core::sc_module_name n, std::uint8_t address,
             const sc_core::sc_time& stretch = sc_core::SC_ZERO_TIME)
        : sc_core::sc_module(n), address_(std::uint8_t(address & 0x7Fu)), stretch_(stretch) {
        i2c.bind(*this);
    }

    // The device answers bytes only, so it does not use the master's bit timing.
    sc_core::sc_time start(const sc_core::sc_time&, const ip::i2cm::bus_timing&) override {
        state_ = state::address; // the pointer is kept: a read sets it, then a repeated START
        return sc_core::SC_ZERO_TIME;
    }
    sc_core::sc_time stop(const sc_core::sc_time&, const ip::i2cm::bus_timing&) override {
        state_ = state::idle;
        return sc_core::SC_ZERO_TIME;
    }

    ip::i2cm::write_reply write(std::uint8_t byte, const sc_core::sc_time&,
                                const ip::i2cm::bus_timing&) override {
        ip::i2cm::write_reply r; // not acknowledged unless addressed (I2CS-01)
        switch (state_) {
        case state::address:
            if ((byte >> 1) != address_) {
                state_ = state::ignoring; // other traffic, until the next START
                return r;
            }
            state_ = (byte & 1u) ? state::sending : state::pointer;
            break;
        case state::pointer:
            pointer_ = byte % register_count; // the byte is acknowledged (I2CS-05)
            state_ = state::receiving;
            break;
        case state::receiving:
            regs_[pointer_] = byte;
            pointer_ = (pointer_ + 1) % register_count;
            ++writes_;
            break;
        default: return r; // idle, ignoring, or a write while it sends
        }
        r.ack = true;
        r.stretch[ip::i2cm::ack_bit] = stretch_;
        return r;
    }

    ip::i2cm::read_reply read(bool master_nack, const sc_core::sc_time&,
                              const ip::i2cm::bus_timing&) override {
        ip::i2cm::read_reply r; // released SDA reads 0xFF
        if (state_ != state::sending) return r;
        r.data = regs_[pointer_];
        pointer_ = (pointer_ + 1) % register_count;
        ++reads_;
        if (master_nack) state_ = state::ignoring; // the master ends the read
        return r;
    }

    std::uint8_t reg(unsigned i) const { return regs_.at(i); }
    std::uint64_t register_writes() const { return writes_; }
    std::uint64_t register_reads() const { return reads_; }

private:
    enum class state { idle, address, pointer, receiving, sending, ignoring };
    std::uint8_t address_;
    sc_core::sc_time stretch_;
    state state_ = state::idle;
    unsigned pointer_ = 0;
    std::array<std::uint8_t, register_count> regs_{};
    std::uint64_t writes_ = 0, reads_ = 0;
};

} // namespace kalam::devices
