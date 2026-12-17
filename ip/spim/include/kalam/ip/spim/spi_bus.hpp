// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spi_bus.hpp
// Created     : 2026-11-27
// Description : Transaction-level SPI device interface seen by the SPI master.
// =============================================================================
// The SPI bus at UT and LT (transaction level): what an SPI device sees of a master. Devices
// implement it; a master's chip-select port binds to one device. Pins are the CX rung's.
//
// `delay` follows blocking-transport timing: the event happens at sc_time_stamp() + delay. Each
// frame carries the master's clock timing (see spi_frame), so a device that works on the clock,
// such as the Kalam-SoC SPI slave, can place every pin change on its edge. A device that only
// answers bytes may ignore it.
#pragma once
#include <systemc>

#include <cstdint>

namespace kalam::ip::spim {

// One byte transfer as the selected device sees it.
//
// The master's clock timing (SPIM-01, SPIM-03, SPIM-06). The transfer starts on the clock edge the
// call names (edge s). spim_sclk idles at the CPOL level and toggles 16 times, toggle j (1 to 16)
// on edge s + j x half. Odd toggles are leading edges, even ones trailing. Each change below is
// made on a clock edge, and the pin holds it from that edge on:
//   CPHA = 0: MOSI carries wire bit 7 from edge s and the next bit from each trailing toggle but
//     the last; the master samples MISO on the leading toggles.
//   CPHA = 1: MOSI carries the next bit from each leading toggle; the master samples MISO on the
//     trailing toggles.
// MOSI holds its last bit after the transfer. spim_miso has no synchroniser (TOP-03 lists only
// the slave's SPI inputs), so a sample on edge e reads the pin as the device drove it in the cycle
// before e.
struct spi_frame {
    std::uint8_t mosi = 0; // wire order: bit 7 is the first bit the master drove (SPIM-01)
    bool cpol = false, cpha = false; // the master's mode during this transfer
    sc_core::sc_time duration;       // 16 x half clocks at LT (SPIM-06); zero at UT
    sc_core::sc_time clock;          // the master's clock period; zero at UT, where no time passes
    std::uint32_t half = 0;          // clocks per spim_sclk half period: CLKDIV + 1, at both rungs
};

class spi_device_if : public virtual sc_core::sc_interface {
public:
    // This device's chip select changed: `selected` is true while its spim_cs_n line is low.
    virtual void chip_select(bool selected, const sc_core::sc_time& delay) = 0;
    // One byte while selected. Returns the byte the device drives on MISO during it, in wire
    // order (bit 7 first). `delay` is the transfer's start.
    virtual std::uint8_t transfer(const spi_frame& frame, const sc_core::sc_time& delay) = 0;
};

} // namespace kalam::ip::spim
