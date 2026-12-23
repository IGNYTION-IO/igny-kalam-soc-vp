// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : engine.cpp
// Created     : 2026-11-14
// Description : Edge engine shared by every IP view.
// =============================================================================
// Kalam IP contract 3: edge engine. See engine.hpp for the rules this file implements.
#include <kalam/ip/engine.hpp>

#include <algorithm>
#include <sstream>

namespace kalam::ip {

namespace {
std::string at_cycle(std::uint64_t c) { return " (cycle " + std::to_string(c) + ")"; }
} // namespace

class engine::stamping_sink final : public output_sink {
    engine& e_;
    std::uint64_t edge_;

public:
    stamping_sink(engine& e, std::uint64_t edge) : e_(e), edge_(edge) {}
    void emit(std::uint32_t port, std::uint32_t value) override {
        ++e_.stats_.records;
        e_.observer_.deliver(output_record{edge_, port, value, e_.epoch_});
    }
};

engine::engine(std::string instance, clocked_core& core, const control_frame& frame,
               fault_sink& faults, engine_observer& observer, std::uint64_t period)
    : instance_(std::move(instance)), core_(core), frame_(frame), faults_(faults),
      observer_(observer), period_(period), inputs_(core.input_count()) {
    if (period_ == 0) throw std::invalid_argument("clock period must be positive");
    const auto n = core_.bus().entry_count();
    stats_.register_reads.assign(n, 0);
    stats_.register_writes.assign(n, 0);
}

void engine::raise(fault_kind kind, const char* code, const std::string& detail,
                   std::uint64_t cycle) {
    if (kind == fault_kind::initiator_contract) ++stats_.contract_errors;
    else ++stats_.model_faults;
    faults_.fault(fault_record{kind, instance_, code, detail, cycle});
    observer_.diagnostic(severity::error, to_string(kind),
                         std::string(code) + ": " + detail + at_cycle(cycle));
}

access_result engine::refuse(fault_kind kind, const char* code, const std::string& detail,
                             std::uint64_t cycle) {
    raise(kind, code, detail, cycle);
    access_result r;
    r.outcome = kind == fault_kind::initiator_contract ? access_outcome::initiator_contract
                                                       : access_outcome::model_fault;
    r.code = code;
    return r;
}

// ---- inputs ---------------------------------------------------------------------------------

void engine::record_input(std::uint32_t port, std::uint64_t time, std::uint32_t value) {
    if (port >= inputs_.size()) throw std::out_of_range("input port");
    auto& h = inputs_[port];
    // Inserted after every entry with time <= `time`: a later call at the same time wins.
    auto at = std::upper_bound(h.begin(), h.end(), time,
                               [](std::uint64_t t, const auto& e) { return t < e.first; });
    h.insert(at, {time, value});
    // The first edge that samples it is time / period + 1. If that edge is already applied, the
    // change is applied at the next unapplied edge instead (LT-INPUT-SKEW).
    if (time / period_ + 1 <= applied_) {
        ++stats_.input_skew;
        if (!skew_reported_) {
            skew_reported_ = true;
            observer_.diagnostic(severity::info, "deviation",
                                 "LT-INPUT-SKEW: input arrived after its sampling edge had been "
                                 "applied; it takes effect at the next edge" +
                                     at_cycle(applied_));
        }
    }
}

void engine::drop_inputs(std::uint32_t port, std::uint64_t time) {
    if (port >= inputs_.size()) throw std::out_of_range("input port");
    auto& h = inputs_[port];
    h.erase(std::find_if(h.begin(), h.end(), [time](const auto& e) { return e.first >= time; }),
            h.end());
}

std::uint32_t engine::sample(std::size_t port, std::uint64_t edge) const {
    const auto& h = inputs_[port];
    const std::uint64_t t = edge * period_; // strictly before t
    std::uint32_t v = 0;                    // undriven input samples 0 (datasheet: VP choice)
    for (const auto& e : h) {
        if (e.first >= t) break;
        v = e.second;
    }
    return v;
}

std::uint64_t engine::next_input_change_edge(std::uint64_t edge) const {
    // Inputs sampled at `edge` stay the same until an entry at time >= edge * period.
    std::uint64_t next = no_cycle;
    const std::uint64_t t = edge * period_;
    for (const auto& h : inputs_)
        for (const auto& e : h)
            if (e.first >= t) {
                next = std::min(next, e.first / period_ + 1);
                break;
            }
    return next;
}

void engine::prune_inputs() {
    const std::uint64_t t = (applied_ + 1) * period_;
    for (auto& h : inputs_) {
        // Keep the last entry before t and everything after it.
        std::size_t keep_from = 0;
        for (std::size_t i = 0; i < h.size() && h[i].first < t; ++i) keep_from = i;
        if (keep_from > 0) h.erase(h.begin(), h.begin() + static_cast<std::ptrdiff_t>(keep_from));
    }
}

// ---- edges ----------------------------------------------------------------------------------

void engine::step_one(std::uint64_t k, const ctrl_state& ctrl) {
    std::vector<std::uint32_t> in(inputs_.size());
    for (std::size_t p = 0; p < in.size(); ++p) in[p] = sample(p, k);

    std::optional<pending> due;
    if (pending_ && pending_->edge <= k) {
        due = pending_;
        pending_.reset();
        if (due->edge < k) {
            raise(fault_kind::model_fault, "missed-edge",
                  "a pending operation for edge " + std::to_string(due->edge) +
                      " was not consumed at its edge",
                  k - 1);
            due.reset();
        } else if (due->epoch != epoch_) {
            raise(fault_kind::model_fault, "stale-epoch",
                  "pending operation from epoch " + std::to_string(due->epoch) +
                      " reached edge " + std::to_string(k) + " in epoch " +
                      std::to_string(epoch_),
                  k - 1);
            due.reset();
        } else {
            const auto c = due->admitted_cycle;
            const bool frame_ok = c > 0 && frame_.published(c) &&
                                  frame_.at(c - 1) == due->admitted_prev &&
                                  frame_.at(c) == due->admitted_now;
            if (!frame_ok) {
                raise(fault_kind::model_fault, "control-mismatch",
                      "pending operation was admitted under a control frame that differs from "
                      "the published one",
                      k - 1);
                due.reset();
            }
        }
    }

    stamping_sink sink(*this, k);
    if (!ctrl.rst_n) {
        // Reset wins at its edge. A pending operation is cancelled, never applied.
        if (due) {
            if (due->reset_case) {
                ++stats_.reset_cancels;
                observer_.diagnostic(severity::info, "reset-cancel",
                                     "an access admitted in the first reset-asserted cycle was "
                                     "cancelled by reset" +
                                         at_cycle(k - 1));
            } else {
                raise(fault_kind::model_fault, "cancel-outside-reset-case",
                      "reset cancelled an operation admitted while reset was not asserted",
                      k - 1);
            }
        }
        ++epoch_;
        ++stats_.reset_edges;
        reset_seen_ = true;
        core_.step(edge_input{k, ctrl, in.data(), in.size(), nullptr, nullptr}, sink);
    } else {
        const regs::write_plan* plan = due && due->is_write ? &due->plan : nullptr;
        const regs::read_receipt* receipt = due && !due->is_write ? &due->receipt : nullptr;
        core_.step(edge_input{k, ctrl, in.data(), in.size(), plan, receipt}, sink);
    }
    applied_ = k;
}

bool engine::advance_to(std::uint64_t target) {
    while (applied_ < target) {
        const std::uint64_t k = applied_ + 1;
        if (!frame_.published(k - 1)) {
            raise(fault_kind::model_fault, "control-unpublished",
                  "edge " + std::to_string(k) + " needs a control snapshot not yet published",
                  k - 1);
            return false;
        }
        const ctrl_state ctrl = frame_.at(k - 1);

        // The longest run of edges k..end with the same control, the same inputs, no pending
        // operation and no autonomous output change.
        std::uint64_t end = target;
        const std::uint64_t ct = frame_.constant_through(k - 1);
        if (ct != no_cycle) end = std::min(end, ct + 1);
        if (pending_) end = std::min(end, pending_->edge - 1);
        const auto in_change = next_input_change_edge(k);
        if (in_change != no_cycle) end = std::min(end, in_change - 1);
        if (const auto out = core_.next_output_edge(applied_)) end = std::min(end, *out - 1);

        if (end < k || !ctrl.rst_n) {
            step_one(k, ctrl);
            if (!ctrl.rst_n && end > k) {
                // Further reset edges repeat the reset state; each one is a new epoch.
                epoch_ += end - k;
                stats_.reset_edges += end - k;
                core_.hold_reset(end - k);
                applied_ = end;
            }
        } else {
            // Running, or before the first reset edge (the core then stays unready).
            std::vector<std::uint32_t> in(inputs_.size());
            for (std::size_t p = 0; p < in.size(); ++p) in[p] = sample(p, k);
            core_.advance_idle(end - k + 1, ctrl, in.data());
            applied_ = end;
        }
    }
    prune_inputs();
    return true;
}

std::optional<std::uint64_t> engine::next_control_edge() const {
    // Edge k uses ctrl(k-1). It is a boundary when k == 1 or ctrl(k-1) != ctrl(k-2).
    const std::uint64_t c = applied_;
    if (!frame_.published(c)) return std::nullopt;
    if (c == 0 || frame_.at(c) != frame_.at(c - 1)) return c + 1;
    const std::uint64_t last = frame_.constant_through(c);
    if (last == no_cycle || last + 1 == no_cycle || !frame_.published(last + 1))
        return std::nullopt;
    return last + 2;
}

std::optional<std::uint64_t> engine::next_deadline() const {
    std::optional<std::uint64_t> d;
    auto take = [&d](std::optional<std::uint64_t> e) {
        if (e) d = d ? std::min(*d, *e) : *e;
    };
    if (pending_) take(pending_->edge);
    take(core_.next_output_edge(applied_));
    take(next_control_edge());
    return d;
}

void engine::power_on() {
    if (powered_ || applied_ != 0) return;
    powered_ = true;
    stamping_sink sink(*this, 0);
    core_.power_on(sink);
}

// ---- access ---------------------------------------------------------------------------------

admission engine::classify(std::uint64_t c) const {
    if (!reset_seen_ || c == 0) return admission::refused_unready;
    const ctrl_state prev = frame_.at(c - 1), now = frame_.at(c);
    // K2: rows in order, first match applies. Every case (a) row precedes case (b).
    if (!prev.rst_n && !now.rst_n) return admission::refused_reset;
    if (prev.boot_hold && now.boot_hold) return admission::refused_hold;
    if (prev.rst_n && !now.rst_n) return admission::first_reset_cycle;
    if (!prev.boot_hold && now.boot_hold) return admission::first_hold_cycle;
    return admission::running;
}

access_result engine::access(regs::op operation, std::uint32_t offset, unsigned length,
                             std::uint8_t byte_enables, std::uint32_t wdata, std::uint64_t c) {
    if (operation != regs::op::read && operation != regs::op::write)
        return refuse(fault_kind::model_fault, "bad-operation",
                      "normal access path called with a debug operation", c);
    if (c < applied_)
        return refuse(fault_kind::model_fault, "access-in-applied-past",
                      "access at cycle " + std::to_string(c) + " after edge " +
                          std::to_string(applied_) + " was applied",
                      c);
    if (!advance_to(c)) {
        access_result r;
        r.outcome = access_outcome::model_fault;
        r.code = "control-unpublished";
        return r;
    }
    if (!frame_.published(c))
        return refuse(fault_kind::model_fault, "control-unpublished",
                      "access needs a control snapshot not yet published", c);

    if (last_access_cycle_ && *last_access_cycle_ == c)
        return refuse(fault_kind::initiator_contract, "second-access-in-cycle",
                      "a second bus access in one cycle (KSB-04)", c);
    last_access_cycle_ = c;

    switch (classify(c)) {
    case admission::refused_unready:
        return refuse(fault_kind::initiator_contract, "access-before-reset",
                      "bus access before the first reset edge", c);
    case admission::refused_reset:
        return refuse(fault_kind::initiator_contract, "access-during-reset",
                      "bus access while reset is applied and still asserted (KSB-04)", c);
    case admission::refused_hold:
        return refuse(fault_kind::initiator_contract, "access-during-boot-hold",
                      "bus access while boot_hold holds the core in reset (KSB-04, RST-02)", c);
    default:
        break;
    }
    const bool reset_case = classify(c) == admission::first_reset_cycle;

    auto& map = core_.bus();
    const auto d = map.decode(operation, offset, length, byte_enables);
    access_result r;
    switch (d.st) {
    case regs::status::contract:
        return refuse(fault_kind::initiator_contract, "malformed-access",
                      "offset, length or alignment outside the bus contract", c);
    case regs::status::subword:
        ++stats_.undefined_accesses;
        observer_.diagnostic(severity::error, "undefined-subword",
                             "peripheral byte/halfword or partial-enable access is undefined "
                             "(MAP-03)" + at_cycle(c));
        r.outcome = access_outcome::undefined_subword;
        r.code = "undefined-subword";
        return r;
    case regs::status::hole:
        ++stats_.holes; // counted apart from register reads and writes
        observer_.diagnostic(severity::info, "hole",
                             "register-less offset: read 0, write ignored (MAP-06)" + at_cycle(c));
        r.outcome = access_outcome::hole;
        r.code = "hole";
        return r;
    case regs::status::blocked:
        ++stats_.blocked_accesses;
        r.outcome = access_outcome::blocked;
        r.code = "blocked";
        r.question = d.question;
        return r;
    case regs::status::ok:
        break;
    }
    r.id = d.id;

    pending p;
    p.edge = c + 1;
    p.epoch = epoch_;
    p.admitted_cycle = c;
    p.admitted_prev = frame_.at(c - 1);
    p.admitted_now = frame_.at(c);
    p.reset_case = reset_case;

    if (operation == regs::op::read) {
        const auto v = map.read(d.id, offset, length);
        if (v.st != regs::status::ok || !v.value_valid) {
            ++stats_.blocked_accesses;
            observer_.diagnostic(
                severity::error, "blocked",
                std::string("read depends on a point the specification leaves open: ") +
                    (v.question ? v.question : "unknown") + at_cycle(c));
            r.outcome = access_outcome::blocked;
            r.code = "blocked";
            r.question = v.question;
            return r;
        }
        ++stats_.reads;
        if (d.id < stats_.register_reads.size()) ++stats_.register_reads[d.id];
        r.rdata = v.value;
        if (map.has_read_effect(d.id)) {
            p.is_write = false;
            p.receipt = map.make_receipt(d.id, epoch_, c + 1);
            pending_ = p;
        }
        return r;
    }

    const auto plan = map.plan_write(d.id, offset, length, byte_enables, wdata, epoch_, c + 1);
    if (plan.st != regs::status::ok) {
        if (plan.st == regs::status::blocked) {
            ++stats_.blocked_accesses;
            observer_.diagnostic(
                severity::error, "blocked",
                "write depends on a point the specification leaves open" + at_cycle(c));
            r.outcome = access_outcome::blocked;
            r.code = "blocked";
            return r;
        }
        return refuse(fault_kind::model_fault, "write-not-admitted",
                      "the core refused a well-formed write plan", c);
    }
    ++stats_.writes;
    if (d.id < stats_.register_writes.size()) ++stats_.register_writes[d.id];
    p.is_write = true;
    p.plan = plan;
    pending_ = p;
    return r;
}

debug_result engine::debug_read(std::uint32_t offset, unsigned length, std::uint8_t byte_enables,
                                std::uint64_t c) {
    debug_result r;
    if (c > applied_ && !advance_to(c)) return r;
    if (!reset_seen_) return r; // nothing is defined before the first reset edge
    const auto& map = core_.bus();
    const auto d = map.decode(regs::op::debug_read, offset, length, byte_enables);
    if (d.st != regs::status::ok) return r;
    const auto v = map.debug_read(d.id, offset, length);
    if (v.st != regs::status::ok || !v.value_valid) return r;
    r.transferred = true; // debug reads never change statistics (C1.6)
    r.value = v.value;
    return r;
}

void engine::debug_write_refused(std::uint64_t c) {
    raise(fault_kind::initiator_contract, "peripheral-debug-write",
          "debug writes reach memories only (boot backdoor)", c);
}

bool engine::backdoor_window(std::uint64_t c) const {
    if (!reset_seen_ || c == 0 || !frame_.published(c)) return false;
    const ctrl_state prev = frame_.at(c - 1), now = frame_.at(c);
    return prev.rst_n && now.rst_n && prev.boot_hold && now.boot_hold;
}

bool engine::debug_write(std::uint32_t offset, unsigned length, std::uint8_t byte_enables,
                         std::uint32_t wdata, std::uint64_t c) {
    auto& map = core_.bus();
    if (!map.accepts_debug_write()) {
        debug_write_refused(c);
        return false;
    }
    if (c < applied_) {
        raise(fault_kind::model_fault, "access-in-applied-past",
              "debug write at cycle " + std::to_string(c) + " after edge " +
                  std::to_string(applied_) + " was applied",
              c);
        return false;
    }
    if (!advance_to(c)) return false;
    const auto d = map.decode(regs::op::debug_write, offset, length, byte_enables);
    if (d.st != regs::status::ok) {
        raise(fault_kind::initiator_contract, "malformed-debug-write",
              "debug write offset, length or alignment outside the memory", c);
        return false;
    }
    if (!backdoor_window(c)) {
        raise(fault_kind::initiator_contract, "debug-write-outside-boot-hold",
              "a backdoor write is accepted only while boot_hold is applied and reset is not "
              "(R6, MEM-02, MEM-04)",
              c);
        return false;
    }
    map.debug_write(d.id, offset, length, byte_enables, wdata); // debug: no statistic (C1.6)
    return true;
}

access_result engine::port_read(std::uint32_t offset, unsigned length, std::uint8_t byte_enables,
                                std::uint64_t c) {
    if (c < applied_)
        return refuse(fault_kind::model_fault, "access-in-applied-past",
                      "port read at cycle " + std::to_string(c) + " after edge " +
                          std::to_string(applied_) + " was applied",
                      c);
    if (!advance_to(c)) {
        access_result r;
        r.outcome = access_outcome::model_fault;
        r.code = "control-unpublished";
        return r;
    }
    if (!reset_seen_)
        return refuse(fault_kind::initiator_contract, "access-before-reset",
                      "port read before the first reset edge", c);
    const auto& map = core_.bus();
    const auto d = map.decode(regs::op::read, offset, length, byte_enables);
    if (d.st != regs::status::ok)
        return refuse(fault_kind::initiator_contract, "malformed-access",
                      "port read offset, length or alignment outside the port contract", c);
    const auto v = map.read(d.id, offset, length);
    if (v.st != regs::status::ok || !v.value_valid)
        return refuse(fault_kind::model_fault, "port-read-invalid",
                      "a port read after reset has no defined value", c);
    ++stats_.reads;
    if (d.id < stats_.register_reads.size()) ++stats_.register_reads[d.id];
    access_result r;
    r.id = d.id;
    r.rdata = v.value;
    return r;
}

// ---- register_map ---------------------------------------------------------------------------

regs::decode_result register_map::decode(regs::op operation, std::uint32_t offset,
                                         unsigned length, std::uint8_t enables) const {
    return core_.registers().decode(operation, offset, length, enables);
}

regs::read_result register_map::read(regs::reg_id id, std::uint32_t, unsigned) const {
    return core_.registers().peek(id); // a register access is always the whole word
}

regs::read_result register_map::debug_read(regs::reg_id id, std::uint32_t offset,
                                           unsigned length) const {
    const auto& bank = core_.registers();
    if (bank.describe().registers[id].mode == regs::access::wo)
        return {regs::status::contract, 0, false, nullptr}; // nothing to show (C1.6)
    return read(id, offset, length);
}

bool register_map::has_read_effect(regs::reg_id id) const {
    return core_.registers().has_read_effect(id);
}

regs::read_receipt register_map::make_receipt(regs::reg_id id, std::uint64_t epoch,
                                              std::uint64_t edge) const {
    return core_.make_receipt(id, epoch, edge);
}

regs::write_plan register_map::plan_write(regs::reg_id id, std::uint32_t, unsigned,
                                          std::uint8_t, std::uint32_t wdata, std::uint64_t epoch,
                                          std::uint64_t edge) const {
    return core_.registers().plan_write(id, wdata, epoch, edge);
}

void register_map::debug_write(regs::reg_id, std::uint32_t, unsigned, std::uint8_t,
                               std::uint32_t) {
    throw std::logic_error("peripheral registers have no debug write");
}

std::size_t register_map::entry_count() const { return core_.registers().describe().count; }

const char* register_map::entry_name(regs::reg_id id) const {
    const auto& d = core_.registers().describe();
    return id < d.count ? d.registers[id].name : nullptr;
}

} // namespace kalam::ip
