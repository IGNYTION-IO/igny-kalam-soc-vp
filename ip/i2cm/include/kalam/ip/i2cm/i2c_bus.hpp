// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : i2c_bus.hpp
// Created     : 2026-11-27
// Description : Transaction-level I2C bus interface between a master and its devices.
// =============================================================================
// The I2C bus at UT and LT (transaction level): what an I2C device sees of a master. Devices
// implement it; a master's bus port binds every device on the bus. Pins (SCL, SDA and their output
// enables) are the CX rung's.
//
// The lines are open drain and wired-AND (section 9): a line reads high only when no device pulls
// it low. So a byte write is acknowledged when any device acknowledges it, a byte read returns the
// AND of what every device drove (a released line reads 1), and in each bit the bus waits for the
// longest clock stretch.
//
// `delay` follows blocking-transport timing: the command starts at sc_time_stamp() + delay. `timing`
// is the master's bit timing for it (see bus_timing), so a device that works on the clock, such as
// the Kalam-SoC I2C slave, can place every line change on its edge. A device that only answers
// bytes may ignore it.
#pragma once
#include <systemc>

#include <array>
#include <cstdint>

namespace kalam::ip::i2cm {

// A WRITE or READ is 9 bits on the bus: the 8 data bits, MSB first, then the ACK bit.
inline constexpr unsigned byte_bits = 9;
inline constexpr unsigned ack_bit = 8;

// For each bit of a byte, how long a device held SCL low beyond the master's own clock: the time
// the master, having released SCL, waits for it to go high (I2CM-02). Zero: not stretched.
using bit_stretch = std::array<sc_core::sc_time, byte_bits>;

// A device's answer to a byte the master writes.
struct write_reply {
    bool ack = false;           // the device pulled SDA low in the ACK clock
    bit_stretch stretch{};      // per bit, I2CM-02
};

// A device's answer to a byte the master reads.
struct read_reply {
    std::uint8_t data = 0xFF;   // what it drove on SDA, MSB first; released bits read 1
    bit_stretch stretch{};      // per bit, I2CM-02
};

// The master's bit timing for one command (I2CM-07, the master's quarter protocol). Every bit is four
// quarters; bit b of a command starts b x (4 x quarter + q1_wait) clocks after the clock edge the
// command starts on (the call's time). Each change below is made on a clock edge, and the line
// holds it from that edge on:
//   quarter 0, at the bit's start: SDA is set. START releases it; STOP pulls it low; a WRITE drives
//     the data bit, MSB first, and releases SDA in the ACK bit; a READ releases it, and in the ACK
//     bit pulls it low unless the master answers NACK.
//   quarter 1, `quarter` clocks later: SCL is released.
//   quarter 2, `quarter + q1_wait` clocks later: START pulls SDA low and STOP releases it. A WRITE
//     (in its ACK bit) and a READ (in each data bit) sample SDA through the master's `sync`-flop
//     synchroniser, so they read the line as it was from the edge `sync + 1` clocks before.
//   quarter 3, `quarter` clocks later: SCL is pulled low, except by STOP.
// START and STOP are one bit; WRITE and READ are nine. A device's clock stretch delays quarter 2
// and everything after it; this timing does not include one.
struct bus_timing {
    sc_core::sc_time clock;    // the master's clock period; zero at UT, where no time passes
    std::uint32_t quarter = 0; // clocks per quarter: PRESC + 1
    std::uint32_t q1_wait = 0; // clocks quarter 1 of every bit waits for the master's synchroniser
    std::uint32_t sync = 0;    // flops in the master's SDA input synchroniser
};

class i2c_device_if : public virtual sc_core::sc_interface {
public:
    // A START or a repeated START condition.
    virtual void start(const sc_core::sc_time& delay, const bus_timing& timing) = 0;
    // A STOP condition.
    virtual void stop(const sc_core::sc_time& delay, const bus_timing& timing) = 0;
    // The master sends `byte` (for an address byte, {addr[6:0], R/W}) and reads the ACK.
    virtual write_reply write(std::uint8_t byte, const sc_core::sc_time& delay,
                              const bus_timing& timing) = 0;
    // The master receives one byte, then answers NACK when `master_nack` is true, else ACK.
    virtual read_reply read(bool master_nack, const sc_core::sc_time& delay,
                            const bus_timing& timing) = 0;
};

} // namespace kalam::ip::i2cm
