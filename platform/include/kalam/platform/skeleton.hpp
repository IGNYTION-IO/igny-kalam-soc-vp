// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : skeleton.hpp
// Created     : 2026-11-14
// Description : Execution domain: clock edges, chip controls, stop and commit barriers.
// =============================================================================
#pragma once
#include <kalam/cpu/views.hpp>
#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace kalam::platform {
class execution_domain : public cpu::execution_services, public ip::control_frame {
public:
    using settler = std::function<void(std::uint64_t, const sc_core::sc_time&)>;
    execution_domain(std::uint64_t hz, std::uint64_t quantum) : quantum_(quantum) {
        const auto second = sc_core::sc_time(1, sc_core::SC_SEC).value();
        if (hz != 25000000 || second % hz != 0) throw std::invalid_argument("clock_hz: admitted Spec v1.2.1 value is 25000000 with exact tick period");
        if (!quantum) throw std::invalid_argument("quantum_cycles must be positive");
        period_ = sc_core::sc_time::from_value(second / hz);
    }
    void schedule(const sc_core::sc_time& time, bool reset_n, bool boot_hold) {
        if (frozen_) throw std::logic_error("raw controls must be fully scripted before execution; live controls are unsupported");
        if (!raw_.empty() && time.value() <= raw_.back().ticks) throw std::invalid_argument("raw control events must have strictly increasing times");
        raw_.push_back({time.value(), reset_n, boot_hold});
    }
    void attach(settler callback) {
        if (frozen_ || !callback) throw std::logic_error("attach a nonempty settler before execution");
        settlers_.push_back(std::move(callback));
    }
    using publication_observer = std::function<void(std::uint64_t, const ip::ctrl_state&)>;
    void observe_publication(publication_observer callback) {
        if (frozen_ || !callback) throw std::logic_error("attach a nonempty publication observer before execution");
        publication_observers_.push_back(std::move(callback));
    }
    void add_commit_barrier(std::uint32_t begin, std::uint64_t end) {
        if (frozen_ || begin >= end || end > (std::uint64_t{1} << 32)) throw std::invalid_argument("invalid or late commit barrier");
        barriers_.emplace_back(begin, end);
    }
    using commit_guard = std::function<bool(const cpu::memory_request&)>;
    void add_commit_barrier(commit_guard guard) {
        if (frozen_ || !guard) throw std::invalid_argument("invalid or late commit guard");
        commit_guards_.push_back(std::move(guard));
    }
    void add_cycle_barrier(std::uint64_t cycle) {
        if (frozen_ || cycle == ip::no_cycle || cycle_barrier(cycle))
            throw std::invalid_argument("invalid, duplicate or late cycle barrier");
        cycle_barriers_.push_back(cycle);
    }
    bool cycle_barrier(std::uint64_t cycle) const override {
        return std::find(cycle_barriers_.begin(), cycle_barriers_.end(), cycle) != cycle_barriers_.end();
    }
    void freeze() { frozen_ = true; }
    bool frozen() const { return frozen_; }
    void request_stop(unsigned code) { exit_code_ = code; stopped_ = true; }
    unsigned exit_code() const { return exit_code_; }
    cpu::control controls(std::uint64_t cycle) const override {
        // RST-04: reset stages start low; boot-hold stages start high and reset
        // synchronously from the preceding synchronized reset value. Either
        // stage's reset dominates the raw hold bit propagating to this cycle.
        if (cycle < 2) return {false, true};
        const bool hold_reset = !reset_at(cycle - 1) || !reset_at(cycle - 2);
        return {reset_at(cycle), hold_reset || raw_before_edge(cycle - 1).boot_hold};
    }
    void publish(std::uint64_t cycle, bool retire) override {
        if (cycle != next_ || cycle == ip::no_cycle) throw std::logic_error("control frame publication must be sequential and once only");
        freeze();
        const auto ctrl = controls(cycle);
        const ip::ctrl_state state{ctrl.reset_n, ctrl.boot_hold, retire};
        if (retire && (!ctrl.reset_n || ctrl.boot_hold)) throw std::logic_error("retirement during reset/hold");
        if (cycle == 0) {
            if (state != previous_) throw std::logic_error("initial control frame must assert reset");
        } else if (state != previous_) history_.set_from(cycle, state);
        history_.publish_through(cycle);
        previous_ = state;
        ++next_;
        for (const auto& observer : publication_observers_) observer(cycle, state);
    }
    sc_core::sc_time period() const override { return period_; }
    std::uint64_t quantum_cycles() const override { return quantum_; }
    bool control_boundary(std::uint64_t cycle) const override {
        if (!cycle) return false;
        const auto a = controls(cycle - 1), b = controls(cycle);
        return a.reset_n != b.reset_n || a.boot_hold != b.boot_hold;
    }
    bool commit_barrier(const cpu::memory_request& request) const override {
        if (request.operation == cpu::memory_op::none) return false;
        for (const auto& range : barriers_)
            if (request.address < range.second && std::uint64_t(request.address) + request.width > range.first) return true;
        for (const auto& guard : commit_guards_) if (guard(request)) return true;
        return false;
    }
    void settle(std::uint64_t edge) override {
        if (edge > next_ || edge < settled_) throw std::logic_error("settle outside published control history");
        if (edge > std::numeric_limits<std::uint64_t>::max() / period_.value()) throw std::overflow_error("settle edge time overflow");
        const auto time = sc_core::sc_time::from_value(edge * period_.value());
        // All participants finish the edge, including counters, before stop is observed.
        for (const auto& callback : settlers_) callback(edge, time);
        settled_ = edge;
    }
    bool stop_requested() const override { return stopped_; }
    bool published(std::uint64_t cycle) const override { return cycle < next_; }
    ip::ctrl_state at(std::uint64_t cycle) const override {
        if (!published(cycle)) throw std::logic_error("control snapshot not published");
        return history_.at(cycle);
    }
    std::uint64_t constant_through(std::uint64_t cycle) const override {
        if (!published(cycle)) throw std::logic_error("control range not published");
        return history_.constant_through(cycle);
    }
private:
    struct raw_event { std::uint64_t ticks; bool reset_n, boot_hold; };
    cpu::control raw_before_edge(std::uint64_t edge) const {
        if (edge > std::numeric_limits<std::uint64_t>::max() / period_.value())
            throw std::overflow_error("control edge time overflow");
        const auto sample = edge * period_.value();
        cpu::control value{false, true};
        // An exactly-on-edge event is sampled at the next edge, regardless of
        // SystemC process order. Event times are strictly increasing.
        for (const auto& event : raw_) {
            if (event.ticks >= sample) break;
            value = {event.reset_n, event.boot_hold};
        }
        return value;
    }
    bool reset_at(std::uint64_t cycle) const {
        return cycle >= 2 && raw_before_edge(cycle - 1).reset_n;
    }
    std::vector<raw_event> raw_;
    std::vector<settler> settlers_;
    std::vector<publication_observer> publication_observers_;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> barriers_;
    std::vector<commit_guard> commit_guards_;
    std::vector<std::uint64_t> cycle_barriers_;
    ip::scripted_control history_{{false, true, false}, 0};
    ip::ctrl_state previous_{false, true, false};
    sc_core::sc_time period_;
    std::uint64_t quantum_, next_ = 0, settled_ = 0;
    bool frozen_ = false;
    bool stopped_ = false;
    unsigned exit_code_ = 0;
};
class skeleton : public sc_core::sc_module {
public:
    cci::cci_param<unsigned> clock_hz{"clock_hz", 25000000u};
    cci::cci_param<unsigned> quantum_cycles{"quantum_cycles", 1u};
    execution_domain domain;
    cpu::view cpu0;
    skeleton(sc_core::sc_module_name name, cpu::rung kind)
        : sc_module(name), domain(clock_hz.get_value(), quantum_cycles.get_value()), cpu0("cpu0", kind, domain) {
        ip::describe_param(clock_hz, {"spec", "Spec v1.2.1 timing", "ut,lt", "mirrored", "chip clock frequency", "25000000"});
        ip::describe_param(quantum_cycles, {"sim", "VP", "ut,lt", "model-only", "maximum CPU lead in clocks", "positive unsigned integer"});
    }
protected:
    void end_of_elaboration() override {
        auto broker = cci::cci_get_broker();
        const std::string prefix = std::string(name()) + ".";
        for (const auto& preset : broker.get_unconsumed_preset_values())
            if (preset.first.compare(0, prefix.size(), prefix) == 0) throw std::invalid_argument("unconsumed platform preset: " + preset.first);
        clock_hz.lock(); quantum_cycles.lock(); domain.freeze();
    }
};
}
