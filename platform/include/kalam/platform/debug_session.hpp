// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : debug_session.hpp
// Created     : 2026-12-02
// Description : Owner-side session API for the gated UT/LT platform.
// =============================================================================
#pragma once
#include <kalam/platform/backdoor_loader.hpp>
#include <riscv/debug/target.hpp>
#include <memory>
#include <thread>

namespace kalam::platform {
struct debug_endpoint {
    std::string address;
    std::uint16_t port;
};
struct debug_session_plan {
    cpu::rung abstraction;
    std::uint64_t cycle_budget;
    bool stop_on_attach;
    std::optional<debug_endpoint> endpoint;
};

enum class session_phase { configured, staged, running, parked, finished };
enum class session_completion { pending, exited, budget, failed, halted };

struct session_halt {
    cpu::halt_reason cause;
    std::uint32_t pc;
    std::uint64_t instret;
    std::uint64_t cycle;
};

struct debug_session_report {
    session_phase phase = session_phase::configured;
    session_completion completion = session_completion::pending;
    std::optional<debug_endpoint> endpoint;
    std::optional<riscv::debug::stop_record> stop;
    std::optional<cpu::debug::snapshot> cpu;
    std::string detail;
    std::optional<session_halt> halt;
};

class debug_session {
public:
    // Use the caller's CCI broker and presets. The caller keeps the output
    // stream alive. One session construction is supported per process.
    static std::unique_ptr<debug_session> make(debug_session_plan, std::ostream&);
    ~debug_session();
    debug_session(const debug_session&) = delete;
    debug_session& operator=(const debug_session&) = delete;

    void stage_imem(std::vector<image_word>);
    // Backends are optional and caller-owned. Bind before the first advance.
    void bind_blocks(cpu::alu_adder_rtl* adder, cpu::br_cmp_rtl* comparator,
                     cpu::alu_rtl* alu = nullptr, cpu::imm_gen_rtl* imm_gen = nullptr,
                     cpu::pc_unit_rtl* pc_unit = nullptr);
    // Acquiring the target opts into resumable debugger halts for this session.
    riscv::debug::target& target();
    // Advance through at most one gate release. Emit a newly settled stop
    // once. A parked stop remains available through report() and target().
    // A sink exception propagates to the caller after the report is updated.
    void advance(riscv::debug::stop_sink&);
    // After prior-client cleanup, replace the token for the current parked stop.
    void renew_stop_token();
    debug_session_report report() const;
private:
    debug_session(debug_session_plan, std::ostream&);
    void require_owner() const;
    struct implementation;
    std::unique_ptr<implementation> impl_;
    std::thread::id owner_;
    debug_session_report report_;
    bool advancing_ = false;
};
}
