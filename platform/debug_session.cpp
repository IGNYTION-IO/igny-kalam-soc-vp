// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : debug_session.cpp
// Created     : 2026-12-02
// Description : Drive and report the CPU debug binding from the owner.
// =============================================================================
#include <kalam/platform/debug_session.hpp>
#include <kalam/debug/binding.hpp>
#include <kalam/platform/decoded_platform.hpp>
#include <atomic>

namespace kalam::platform {
namespace rsp = riscv::debug;
struct debug_session::implementation {
    decoded_platform soc;
    kalam::debug::binding binding;
    std::optional<std::uint64_t> published_sequence;

    implementation(const debug_session_plan& plan, std::ostream& output)
        : soc("soc", plan.abstraction, output), binding(soc, plan.stop_on_attach) {
        if (plan.stop_on_attach || plan.endpoint) soc.cpu0.require_debugger_view();
        soc.cpu0.set_terminal_halts(!plan.stop_on_attach && !plan.endpoint);
        soc.cpu0.run_cycles(plan.cycle_budget);
    }
};

std::unique_ptr<debug_session> debug_session::make(debug_session_plan plan, std::ostream& output) {
    if (plan.cycle_budget == 0 || (plan.abstraction != cpu::rung::ut && plan.abstraction != cpu::rung::lt))
        throw std::invalid_argument("debug session requires UT or LT and a positive cycle budget");
    if (plan.endpoint && (plan.endpoint->address.empty() || plan.endpoint->port == 0))
        throw std::invalid_argument("debug endpoint must contain a bound address and port");
    static std::atomic<bool> construction_attempted{false};
    if (sc_core::sc_get_status() != sc_core::SC_ELABORATION || construction_attempted.exchange(true))
        throw std::logic_error("debug session supports one SystemC composition per process");
    return std::unique_ptr<debug_session>(new debug_session(std::move(plan), output));
}

debug_session::debug_session(debug_session_plan plan, std::ostream& output)
    : impl_(std::make_unique<implementation>(plan, output)), owner_(std::this_thread::get_id()) {
    report_.endpoint = std::move(plan.endpoint);
}

debug_session::~debug_session() = default;

void debug_session::require_owner() const {
    if (std::this_thread::get_id() != owner_ || sc_core::sc_get_status() == sc_core::SC_RUNNING)
        throw std::logic_error("debug session operation requires the SystemC owner executor");
}

void debug_session::stage_imem(std::vector<image_word> words) {
    require_owner();
    if (report_.phase != session_phase::configured)
        throw std::logic_error("debug session accepts one staged image");
    if (words.empty()) throw std::invalid_argument("debug session requires a nonempty IMEM image");
    impl_->soc.loader.stage(std::move(words));
    report_.phase = session_phase::staged;
}

rsp::target& debug_session::target() {
    require_owner();
    impl_->soc.cpu0.require_debugger_view();
    impl_->soc.cpu0.set_terminal_halts(false);
    return impl_->binding;
}

void debug_session::bind_blocks(cpu::alu_adder_rtl* adder, cpu::br_cmp_rtl* comparator,
                                cpu::alu_rtl* alu, cpu::imm_gen_rtl* imm_gen,
                                cpu::pc_unit_rtl* pc_unit) {
    require_owner();
    impl_->soc.cpu0.bind_blocks(adder, comparator, alu, imm_gen, pc_unit);
}

debug_session_report debug_session::report() const {
    require_owner();
    return report_;
}

void debug_session::renew_stop_token() {
    require_owner();
    if (advancing_ || report_.phase != session_phase::parked)
        throw std::logic_error("stop token renewal requires a parked session");

    auto current = impl_->binding.inspect();
    auto* stop = std::get_if<rsp::stop_record>(&current);
    if (!stop || stop->terminal)
        throw std::logic_error("stop token renewal requires a live parked stop");
    auto cpu = impl_->soc.cpu0.inspect();
    cpu.state = impl_->soc.cpu0.invalidate_preview(cpu.state);
    stop->state = {cpu.state.epoch, cpu.state.sequence, cpu.state.revision};
    report_.stop = std::move(*stop);
    report_.cpu = std::move(cpu);
}

void debug_session::advance(rsp::stop_sink& sink) {
    require_owner();
    if (advancing_ || report_.phase == session_phase::configured || report_.phase == session_phase::finished)
        throw std::logic_error("debug session cannot advance in this phase");

    struct reset_flag {
        bool& flag;
        ~reset_flag() { flag = false; }
    } reset{advancing_};
    advancing_ = true;
    try {
        const auto stop = impl_->binding.advance();
        if (!stop) {
            report_.phase = session_phase::running;
            report_.stop.reset();
            report_.cpu.reset();
            return;
        }

        const auto cpu_stop = impl_->soc.cpu0.inspect();
        report_.cpu = cpu_stop;
        report_.stop = stop;
        report_.phase = stop->terminal ? session_phase::finished : session_phase::parked;
        if (stop->terminal) {
            switch (stop->reason) {
            case rsp::stop_kind::exit:
                if (!stop->exit_value) throw std::logic_error("terminal EXIT lacks a committed value");
                report_.completion = session_completion::exited;
                break;
            case rsp::stop_kind::budget:
                report_.completion = session_completion::budget;
                break;
            case rsp::stop_kind::target_halt:
                if (!cpu_stop.registers || !cpu_stop.halted || cpu_stop.cause == cpu::halt_reason::none)
                    throw std::logic_error("CPU halt lacks a settled halt snapshot");
                report_.halt = session_halt{cpu_stop.cause,
                                            impl_->soc.cpu0.rtl_halt_pc().value_or(cpu_stop.registers->pc),
                                            cpu_stop.retired, cpu_stop.cycles};
                report_.completion = session_completion::halted;
                break;
            default:
                report_.completion = session_completion::failed;
                report_.detail = stop->target_code;
                break;
            }
        }
    } catch (const std::exception& error) {
        report_.phase = session_phase::finished;
        report_.completion = session_completion::failed;
        report_.stop.reset();
        report_.cpu.reset();
        report_.detail = error.what();
        return;
    }

    const auto& stop = *report_.stop;
    if (impl_->published_sequence != stop.state.sequence) {
        impl_->published_sequence = stop.state.sequence;
        sink.stopped(stop);
    }
}
}
