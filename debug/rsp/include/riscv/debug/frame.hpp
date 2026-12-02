// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : frame.hpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol frame component.
// =============================================================================
#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace riscv::debug {
inline constexpr std::size_t packet_limit = 4096;
enum class wire_kind { packet, acknowledge, negative_acknowledge, interrupt, invalid };
struct wire_event { wire_kind kind; std::string data; };
// Incremental, bounded wire parsing; checksum precedes escape decoding.
class frame_decoder {
public:
    std::vector<wire_event> feed(std::string_view);
    void reset();
private:
    enum class phase { idle, data, high, low } phase_ = phase::idle;
    std::string data_;
    unsigned sum_ = 0, received_ = 0;
    bool escaped_ = false, overflow_ = false;
};
std::string encode_frame(std::string_view);
}
