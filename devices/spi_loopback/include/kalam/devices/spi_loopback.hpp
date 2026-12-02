// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spi_loopback.hpp
// Created     : 2026-11-27
// Description : SPI loopback test device: MISO wired to MOSI.
// =============================================================================
// SPI loopback test device (UT/LT, transaction level): MISO is wired to MOSI, so while it is
// selected a master receives each byte it sends, in every mode and bit order. It has no
// register, memory or command set; it is a board wire, not a part.
#pragma once
#include <kalam/ip/spim/spi_bus.hpp>

#include <cstdint>

namespace kalam::devices {

class spi_loopback final : public sc_core::sc_module, public ip::spim::spi_device_if {
public:
    sc_core::sc_export<ip::spim::spi_device_if> spi{"spi"};

    explicit spi_loopback(sc_core::sc_module_name n) : sc_core::sc_module(n) { spi.bind(*this); }

    void chip_select(bool selected, const sc_core::sc_time&) override {
        if (selected && !selected_) ++selections_;
        selected_ = selected;
    }
    std::uint8_t transfer(const ip::spim::spi_frame& f, const sc_core::sc_time&) override {
        ++bytes_;
        return f.mosi; // wire order both ways: the bits come back in the order they left
    }

    bool selected() const { return selected_; }
    std::uint64_t bytes() const { return bytes_; }
    std::uint64_t selections() const { return selections_; }

private:
    bool selected_ = false;
    std::uint64_t bytes_ = 0, selections_ = 0;
};

} // namespace kalam::devices
