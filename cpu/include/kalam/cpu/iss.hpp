// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : iss.hpp
// Created     : 2026-11-13
// Description : RV32I instruction-set core: architectural state, issue and retirement.
// =============================================================================
#pragma once
#include <kalam/cpu/blocks.hpp>
#include <array>
#include <cstdint>
#include <optional>

namespace kalam::cpu {
enum class halt_reason : std::uint8_t {
    none, illegal, ecall, ebreak, misaligned_load, misaligned_store, misaligned_target
};
enum class memory_op : std::uint8_t { none, load, store };
struct memory_request {
    memory_op operation = memory_op::none;
    std::uint32_t address = 0, wdata = 0;
    unsigned width = 0;
    std::uint8_t byte_enables = 0;
};
struct control {
    bool reset_n = true;
    bool boot_hold = false;
};
struct architectural_state {
    std::array<std::uint32_t,32> x{};
    std::uint32_t pc = 0;
    bool initialized = false, halted = false;
    halt_reason cause = halt_reason::none;
};

constexpr std::uint32_t fetch_address(std::uint32_t pc) { return pc & ~std::uint32_t{3}; }

struct shadow_difference {
    const char* port;
    std::uint32_t rtl, model;
    void report(std::uint64_t cycle, std::uint32_t pc) const;
};

class view;
class iss;
class issue {
    friend class iss;
    friend class view;
    const iss* owner_ = nullptr;
    std::uint64_t generation_ = 0;
    control control_{};
    std::uint32_t instruction_ = 0, pc_ = 0, next_pc_ = 0, value_ = 0;
    unsigned rd_ = 0;
    bool idle_ = true, load_signed_ = false;
    memory_request memory_{};
    halt_reason halt_ = halt_reason::none;
    pc_unit_rtl::inputs pc_inputs_{};
    std::optional<shadow_difference> difference_;
    void check_shadow(std::uint64_t cycle) const;
public:
    const memory_request& memory() const { return memory_; }
    std::uint32_t pc() const { return pc_; }
    std::uint32_t instruction() const { return instruction_; }
    bool retires() const { return !idle_ && halt_ == halt_reason::none; }
    bool clock_eligible() const { return control_.reset_n && !control_.boot_hold; }
    halt_reason cause() const { return halt_; }
};
class retirement {
    friend class iss;
    issue issue_{};
    std::uint32_t value_ = 0;
public:
    bool retires() const { return issue_.retires(); }
    bool clock_eligible() const { return issue_.clock_eligible(); }
    const memory_request& memory() const { return issue_.memory(); }
};
struct edge_result {
    bool retired = false, clock_eligible = false, register_write = false, halted = false;
    unsigned rd = 0;
    std::uint32_t value = 0, pc_before = 0, pc_after = 0;
    halt_reason cause = halt_reason::none;
    std::optional<shadow_difference> difference;
    std::uint32_t shadow_pc = 0;
};

class iss {
    friend class view;
    architectural_state state_{};
    std::uint64_t generation_ = 0;
    alu_adder_rtl* adder_ = nullptr;
    br_cmp_rtl* comparator_ = nullptr;
    alu_rtl* alu_ = nullptr;
    imm_gen_rtl* imm_gen_ = nullptr;
    pc_unit_rtl* pc_unit_ = nullptr;
    std::uint32_t model_pc_ = 0;
    bool shadow_pc_unit_ = false;
    bool shadow_adder_ = false, shadow_comparator_ = false;
    bool shadow_alu_ = false, shadow_imm_gen_ = false;
    void validate(const issue&) const;
    void debug_replace(const std::array<std::uint32_t, 32>& x, std::uint32_t pc);
    void invalidate_issues() { ++generation_; }
public:
    iss() = default;
    iss(const iss&) = delete;
    iss& operator=(const iss&) = delete;
    const architectural_state& state() const { return state_; }
    void reset();
    issue prepare(std::uint32_t instruction, control ctrl = {}) const;
    retirement resolve(const issue&, std::optional<std::uint32_t> read_word = std::nullopt) const;
    edge_result commit(const retirement&);
};
}
