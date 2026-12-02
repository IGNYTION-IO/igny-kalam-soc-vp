// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : ip_bindings.hpp
// Created     : 2026-11-26
// Description : Binding of IP views to the CPU's execution domain.
// =============================================================================
#pragma once
#include <kalam/platform/skeleton.hpp>
#include <kalam/ip/counters/counters_views.hpp>

namespace kalam::platform {
// One adapter per execution domain. The caller owns the IPs and sticky fault sink;
// they and this adapter must outlive execution. It neither decodes nor models an IP.
class ip_bindings {
public:
    ip_bindings(execution_domain& domain, const ip::sticky_fault_sink& faults)
        : domain_(domain), faults_(faults) {
        domain_.observe_publication([this](auto cycle, const auto& ctrl) { publish(cycle, ctrl); });
        domain_.attach([this](auto edge, const auto& time) { settle(edge, time); });
    }
    ip_bindings(const ip_bindings&) = delete;
    ip_bindings& operator=(const ip_bindings&) = delete;
    void add(ip::lt_view_base& view) {
        if (view.period() != domain_.period()) throw std::invalid_argument("IP period differs from execution domain");
        admit(view);
        timed_.push_back(&view);
    }
    void add(ip::ut_view_base& view) {
        if (auto* counter = dynamic_cast<ip::counters::ut*>(&view)) add(*counter);
        else add_untimed(view, {});
    }
    void add(ip::counters::ut& view) {
        add_untimed(view, [&view](auto n) { view.retired(n); });
    }
    void check() const {
        for (const auto* view : views_)
            if (!view->refusals().empty()) throw std::invalid_argument(view->refusals().front());
        if (!faults_.empty()) {
            const auto& fault = *faults_.first();
            throw std::runtime_error(std::string("KALAM_IP_FAULT ") + ip::to_string(fault.kind) +
                                     " " + fault.instance + " " + fault.code + " " + fault.detail +
                                     " cycle=" + std::to_string(fault.cycle));
        }
    }
private:
    struct untimed_participant {
        ip::ut_view_base* view;
        std::function<void(std::uint64_t)> retired;
        std::uint64_t settled = 0;
        bool initialized = false;
        ip::ctrl_state previous{};
    };
    execution_domain& domain_;
    const ip::sticky_fault_sink& faults_;
    std::vector<ip::view_base*> views_;
    std::vector<ip::lt_view_base*> timed_;
    std::vector<untimed_participant> untimed_;
    void admit(ip::view_base& view) {
        if (domain_.frozen()) throw std::logic_error("bind IPs before elaboration freezes the domain");
        if (std::find(views_.begin(), views_.end(), &view) != views_.end())
            throw std::invalid_argument("IP is already bound to this adapter");
        views_.push_back(&view);
    }
    void add_untimed(ip::ut_view_base& view, std::function<void(std::uint64_t)> retired) {
        admit(view);
        untimed_.push_back({&view, std::move(retired), 0, false, {}});
    }
    void publish(std::uint64_t cycle, const ip::ctrl_state& ctrl) {
        check();
        // Publishing extends the shared horizon. Re-arm each view's existing wake-up
        // at kernel time so a newly known reset/output edge cannot be missed in a quantum.
        // settle(now) does not advance a decoupled target backward or drain a future edge.
        for (auto* view : timed_) view->settle(sc_core::sc_time_stamp());
        for (auto& participant : untimed_) {
            if (cycle != participant.settled)
                throw std::logic_error("UT participants require settlement at every CPU cycle");
            // Apply only the current published control. Preparing next-cycle controls at
            // settlement would erase a final retirement if the run stops on this edge.
            if (!ctrl.rst_n && (!participant.initialized || participant.previous.rst_n))
                participant.view->reset();
            if (ctrl.rst_n) participant.view->set_boot_hold(ctrl.boot_hold);
            participant.initialized = true;
            participant.previous = ctrl;
        }
        check();
    }
    void settle(std::uint64_t edge, const sc_core::sc_time& time) {
        check();
        if (!timed_.empty() && sc_core::sc_time_stamp() != time)
            throw std::logic_error("LT participant settlement requires the real kernel closing edge");
        for (auto* view : timed_) view->settle(time);
        for (auto& participant : untimed_) {
            if (edge == participant.settled) continue;
            if (edge != participant.settled + 1 || !domain_.published(participant.settled))
                throw std::logic_error("UT settlement must close exactly one published cycle");
            if (domain_.at(participant.settled).retire && participant.retired) participant.retired(1);
            participant.settled = edge;
        }
        check();
    }
};
}
