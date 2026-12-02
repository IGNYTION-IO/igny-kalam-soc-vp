// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : target.hpp
// Created     : 2026-11-29
// Description : Transport-independent RISC-V debug target contract.
// =============================================================================
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace riscv::debug {
using hart_id = std::uint64_t;
using bytes = std::vector<std::uint8_t>;
enum class error_kind { not_ready, busy, range, stale, terminal, capacity, capability, access };
struct error { error_kind kind; std::string detail; };
template<class T> using result = std::variant<T, error>;
struct accepted {};
struct token { std::uint64_t epoch, sequence, revision; };
enum class base_isa { i, e };
enum class reg_kind { gpr, pc, fpr, csr };
struct reg_desc {
    std::uint32_t number, architectural_index, bits;
    reg_kind kind;
    std::string name, feature;
    bool writable;
};
struct hart_desc {
    hart_id id;
    unsigned xlen, gpr_count;
    base_isa base;
    std::vector<std::string> extensions;
    std::vector<reg_desc> registers;
};
enum class region_kind { rom, ram };
struct region {
    std::uint64_t address, length;
    region_kind kind;
    bool readable, writable, software_patch;
};
struct capabilities {
    bool execute_points, software_points, read_watch, write_watch, access_watch;
    std::uint32_t max_points;
};
struct description {
    std::vector<hart_desc> harts;
    std::vector<region> memory;
    capabilities operations;
    std::vector<std::string> readonly_monitor_prefixes;
};
struct reg_value { std::uint32_t number; bytes value; };
enum class stop_kind {
    attach, interrupt, hardware_break, software_break, write_watch, read_watch,
    access_watch, step, target_halt, budget, exit, failure, disconnect
};
struct stop_record {
    token state;
    hart_id hart;
    stop_kind reason;
    std::uint8_t signal;
    bool terminal;
    std::optional<std::uint64_t> address, exit_value;
    std::string target_code;
};
enum class run_kind { continue_run, single_step };
struct run_action {
    hart_id hart;
    run_kind kind;
    std::optional<std::uint64_t> new_pc;
};
enum class point_kind { hardware_execute, software_execute, write, read, access };
struct point { point_kind kind; std::uint64_t address, length; };
class stop_sink {
public:
    virtual ~stop_sink() = default;
    virtual void stopped(const stop_record&) = 0;
};
class target {
public:
    virtual ~target() = default;
    virtual const description& describe() const = 0;
    virtual result<stop_record> inspect() const = 0;
    virtual result<std::vector<reg_value>> read_registers(token, hart_id,
        const std::vector<std::uint32_t>& numbers) const = 0;
    virtual result<token> write_registers(token, hart_id,
        const std::vector<reg_value>& values) = 0;
    virtual result<bytes> read_memory(token, hart_id, std::uint64_t address,
        std::size_t length) const = 0;
    virtual result<token> write_memory(token, hart_id, std::uint64_t address,
        const bytes&) = 0;
    virtual result<token> change_point(token, hart_id, point, bool insert) = 0;
    virtual result<accepted> resume(token, const std::vector<run_action>&) = 0;
    virtual void request_halt_all() noexcept = 0;
    virtual result<std::string> monitor(token, const std::vector<std::string>&) const = 0;
};
}
