// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : debug.hpp
// Created     : 2026-11-30
// Description : Transport-independent RV32I debug values and refusal types.
// =============================================================================
#pragma once
#include <kalam/cpu/iss.hpp>
#include <optional>
#include <stdexcept>

namespace kalam::cpu::debug {
enum class error_kind { not_ready, busy, range, stale, terminal, capacity, capability };
class error : public std::logic_error {
public:
    error(error_kind kind, const char* message) : std::logic_error(message), kind_(kind) {}
    error_kind kind() const noexcept { return kind_; }
private:
    error_kind kind_;
};

struct token {
    std::uint64_t epoch = 0, sequence = 0, revision = 0;
    friend bool operator==(token a, token b) {
        return a.epoch == b.epoch && a.sequence == b.sequence && a.revision == b.revision;
    }
    friend bool operator!=(token a, token b) { return !(a == b); }
};
struct register_file { std::array<std::uint32_t, 32> x; std::uint32_t pc; };
enum class stop_reason { attach, interrupt, execute, access_watch, write_watch, read_watch,
                         step, target_halt, budget, exit, failure };
enum class run_mode { continue_run, single_step };
enum class point_kind { execute, access, write, read };

struct point {
    point_kind kind;
    std::uint64_t address, length;
    friend bool operator==(const point& a, const point& b) {
        return a.kind == b.kind && a.address == b.address && a.length == b.length;
    }
};
inline constexpr unsigned max_points = 64;
struct arrival { std::uint64_t cycle; bool terminal; };
struct snapshot {
    token state;
    std::optional<register_file> registers;
    std::uint64_t cycles = 0, retired = 0, settled_edge = 0, ticks = 0;
    stop_reason reason = stop_reason::failure;
    bool halted = false, terminal = false;
    halt_reason cause = halt_reason::none;
    std::optional<std::uint32_t> address, exit_code;
};
}
