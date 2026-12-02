// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : types.hpp
// Created     : 2026-11-13
// Description : Shared register types and access results.
// =============================================================================
#pragma once
#include <cstddef>
#include <cstdint>

namespace kalam::regs {
enum class op : std::uint8_t { read, write, debug_read, debug_write };
enum class status : std::uint8_t { ok, hole, subword, contract, blocked };
enum class access : std::uint8_t { rw, ro, wo, mixed, w1c };
enum class reset_kind : std::uint8_t { specified, unspecified, not_storage };
enum class value_source : std::uint8_t { stored, computed, zero };
enum class read_effect : std::uint8_t { none, latch_high, clear_rx_valid };
enum class write_effect : std::uint8_t;
using reg_id = std::uint16_t;
inline constexpr reg_id invalid_id = UINT16_MAX;

struct decode_result { status st; reg_id id; const char* question; };
struct read_result { status st; std::uint32_t value; bool value_valid; const char* question; };
struct read_receipt { reg_id id; std::uint64_t epoch, edge, snapshot; };
struct write_plan {
    status st;
    reg_id id;
    std::uint64_t epoch, edge;
    std::uint32_t store_mask, store_bits, w1c_bits, wdata;
};
struct field_desc {
    const char* name;
    unsigned lsb, width;
    access mode;
    value_source source;
};
struct reg_desc {
    reg_id id;
    const char* name;
    std::uint32_t offset;
    access mode;
    reset_kind reset_type;
    std::uint32_t reset_value;
    std::uint32_t stored_mask, computed_mask, readable_mask, writable_mask, w1c_mask;
    read_effect on_read;
    write_effect on_write;
    const field_desc* fields;
    std::size_t field_count;
    const char* references;
    const char* certainty;
    const char* conditional_question;
    const char* conditional_history;
    const char* array_parameter;
    int array_index;
};
struct bank_desc {
    const char* instance;
    const char* ip;
    std::uint32_t base;
    unsigned slot, window_bytes;
    const reg_desc* registers;
    std::size_t count;
    const char* structural_defaults_json;
};
class bank_hooks {
public:
    virtual read_result computed_value(reg_id) const = 0;
    virtual read_receipt make_receipt(reg_id, std::uint64_t epoch, std::uint64_t edge) const = 0;
    virtual status admit_write(const write_plan&) const = 0;
protected:
    ~bank_hooks() = default;
};
}
