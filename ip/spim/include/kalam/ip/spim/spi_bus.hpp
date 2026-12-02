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
// `delay` follows blocking-transport timing: the event happens at sc_time_stamp() + delay.
#pragma once
#include <systemc>

#include <cstdint>

namespace kalam::ip::spim {

// One byte transfer as the selected device sees it.
struct spi_frame {
    std::uint8_t mosi = 0; // wire order: bit 7 is the first bit the master drove (SPIM-01)
    bool cpol = false, cpha = false; // the master's mode during this transfer
    sc_core::sc_time duration;       // 16 x (CLKDIV + 1) clocks at LT (SPIM-06); zero at UT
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
