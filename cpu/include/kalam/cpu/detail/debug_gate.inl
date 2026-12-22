// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : debug_gate.inl
// Created     : 2026-11-30
// Description : Owner-thread debug control for the SystemC CPU view.
// =============================================================================
namespace kalam::cpu {

inline void view::enable_debug_gate(instruction_reader read, bool attach, exit_reader exit) {
    if (gate_ || started_ || sc_core::sc_get_status() != sc_core::SC_ELABORATION)
        throw debug::error(debug::error_kind::busy, "configure the debug gate before simulation");
    if (!read || services_.quantum_cycles() != 1)
        throw debug::error(debug::error_kind::capability, "debug gate needs a pure IMEM reader and quantum 1");
    auto gate = std::make_unique<gate_state>();
    gate->read = std::move(read);
    gate->exit = std::move(exit);
    gate->owner = std::this_thread::get_id();
    gate->attach = attach;
    gate->points.reserve(debug::max_points);
    gate_ = std::move(gate);
}

inline view::gate_state& view::host_gate() const {
    if (!gate_) throw debug::error(debug::error_kind::not_ready, "CPU debug gate is disabled");
    if (std::this_thread::get_id() != gate_->owner || sc_core::sc_get_status() == sc_core::SC_RUNNING)
        throw debug::error(debug::error_kind::busy, "CPU debug operation requires the parked owner executor");
    return *gate_;
}

inline void view::set_terminal_halts(bool enabled) {
    host_gate().terminal_halts = enabled;
}

inline void view::require_quiescent() {
    if (sc_core::sc_pending_activity_at_current_time())
        throw debug::error(debug::error_kind::busy, "drain current-time SystemC activity before using the debug gate");
}

inline std::optional<debug::arrival> view::at_gate() const {
    const auto& g = host_gate();
    if (g.phase == gate_phase::running || g.phase == gate_phase::released) return {};
    return debug::arrival{result_.cycles, g.phase == gate_phase::terminal};
}

inline debug::snapshot view::inspect() const {
    const auto& g = host_gate();
    if (!g.stop || (g.phase != gate_phase::stopped && g.phase != gate_phase::terminal))
        throw debug::error(debug::error_kind::not_ready, "no prepared CPU stop snapshot");
    require_quiescent();
    return *g.stop;
}

inline view::gate_state& view::stopped_gate(debug::token token) const {
    auto& g = host_gate();
    if (g.phase == gate_phase::terminal)
        throw debug::error(debug::error_kind::terminal, "CPU debug run is terminal");
    if (g.phase != gate_phase::stopped)
        throw debug::error(debug::error_kind::busy, "CPU debug mutation requires a prepared stop");
    require_quiescent();
    if (token != g.token)
        throw debug::error(debug::error_kind::stale, "CPU debug stop token is stale");
    return g;
}

inline void view::require_editable(control ctrl, const architectural_state& state) {
    if (!state.initialized || !ctrl.reset_n || ctrl.boot_hold)
        throw debug::error(debug::error_kind::not_ready, "register edit requires an initialized released CPU");
    if (state.halted)
        throw debug::error(debug::error_kind::capability, "architectural halt requires hardware reset or boot hold");
}

inline void view::discard_preview(gate_state& g) {
    ++g.issue_revision;
    g.pending.reset();
    g.skip_watch = false;
    core_.invalidate_issues();
}

inline debug::snapshot view::write_registers(debug::token token, const debug::register_file& regs) {
    auto& g = stopped_gate(token);
    require_editable(services_.controls(result_.cycles), core_.state());
    if (regs.x[0] != 0 || (regs.pc & 3))
        throw debug::error(debug::error_kind::range, "register edit requires x0=0 and word-aligned PC");
    core_.debug_replace(regs.x, regs.pc);
    discard_preview(g);
    g.settled = core_.state();
    ++g.token.revision;
    g.stop->state = g.token;
    g.stop->registers = regs;
    return *g.stop;
}

inline debug::token view::invalidate_preview(debug::token token, bool image_replaced) {
    auto& g = stopped_gate(token);
    discard_preview(g);
    if (image_replaced) ++g.token.epoch;
    ++g.token.revision;
    g.stop->state = g.token;
    return g.token;
}

inline void view::validate_point(debug::point p) {
    constexpr auto limit = std::uint64_t{1} << 32;
    if (p.address >= limit || p.length == 0 || p.length > limit - p.address ||
        (p.kind == debug::point_kind::execute && ((p.address & 3) || p.length != 4)))
        throw debug::error(debug::error_kind::range, "invalid RV32I debug point interval");
    switch (p.kind) {
    case debug::point_kind::execute: case debug::point_kind::access:
    case debug::point_kind::read: case debug::point_kind::write: return;
    }
    throw debug::error(debug::error_kind::capability, "unsupported CPU debug point type");
}

inline debug::token view::insert_point(debug::token token, debug::point p) {
    auto& g = stopped_gate(token);
    validate_point(p);
    if (std::find(g.points.begin(), g.points.end(), p) == g.points.end()) {
        if (g.points.size() == debug::max_points)
            throw debug::error(debug::error_kind::capacity, "CPU debug point capacity reached");
        g.points.push_back(p);
        ++g.token.revision;
        g.stop->state = g.token;
    }
    return g.token;
}

inline debug::token view::remove_point(debug::token token, debug::point p) {
    auto& g = stopped_gate(token);
    validate_point(p);
    if (const auto it = std::find(g.points.begin(), g.points.end(), p); it != g.points.end()) {
        g.points.erase(it);
        ++g.token.revision;
        g.stop->state = g.token;
    }
    return g.token;
}

inline void view::resume(debug::token token, debug::run_mode mode, std::optional<std::uint64_t> pc) {
    auto& g = stopped_gate(token);
    const auto& state = core_.state();
    if (mode != debug::run_mode::continue_run && mode != debug::run_mode::single_step)
        throw debug::error(debug::error_kind::capability, "unsupported CPU debug run mode");
    if (mode == debug::run_mode::single_step && state.halted)
        throw debug::error(debug::error_kind::capability, "single step cannot leave architectural halt");
    if (pc) {
        require_editable(services_.controls(result_.cycles), state);
        if (*pc > UINT32_MAX || (*pc & 3))
            throw debug::error(debug::error_kind::range, "resume requires a word-aligned RV32I PC");
        core_.debug_replace(state.x, static_cast<std::uint32_t>(*pc));
        discard_preview(g);
        g.settled = core_.state();
    }
    if (g.stop->reason == debug::stop_reason::execute)
        g.skip_execute_pc = g.stop->address;
    if (!pc && g.pending && g.stop->address && g.stop->registers &&
        g.pending->pc == state.pc &&
        (g.stop->reason == debug::stop_reason::access_watch ||
         g.stop->reason == debug::stop_reason::write_watch ||
         g.stop->reason == debug::stop_reason::read_watch))
        g.skip_watch = true;
    g.step = mode == debug::run_mode::single_step;
    g.stop.reset();
    g.phase = gate_phase::armed;
}

inline std::optional<std::pair<debug::stop_reason, std::uint32_t>>
view::watch_match(const std::vector<debug::point>& points, const memory_request& request) {
    if (request.operation == memory_op::none) return {};
    const auto base = std::uint64_t(request.address & ~3u);
    // Byte order is primary. For one byte, access takes precedence over the
    // applicable directional point, independent of insertion order.
    for (unsigned lane = 0; lane < 4; ++lane) {
        if (!(request.byte_enables & (1u << lane))) continue;
        const auto byte = static_cast<std::uint32_t>(base + lane);
        bool directional = false;
        for (const auto& p : points) {
            if (byte < p.address || byte - p.address >= p.length) continue;
            if (p.kind == debug::point_kind::access)
                return std::pair{debug::stop_reason::access_watch, byte};
            directional |= (p.kind == debug::point_kind::write && request.operation == memory_op::store) ||
                           (p.kind == debug::point_kind::read && request.operation == memory_op::load);
        }
        if (directional)
            return std::pair{request.operation == memory_op::store ? debug::stop_reason::write_watch
                                                                  : debug::stop_reason::read_watch, byte};
    }
    return {};
}

inline debug::snapshot view::make_stop(gate_state& g, debug::stop_reason reason,
                                       std::optional<std::uint32_t> address, bool terminal) {
    debug::snapshot stop;
    ++g.token.sequence;
    stop.state = g.token;
    if (g.settled.initialized) stop.registers = debug::register_file{g.settled.x, g.settled.pc};
    stop.cycles = stop.settled_edge = g.edge;
    stop.retired = g.retired;
    stop.ticks = g.ticks;
    stop.halted = g.settled.halted;
    stop.cause = g.settled.cause;
    stop.reason = reason;
    stop.address = address;
    stop.terminal = terminal;
    if (reason == debug::stop_reason::exit && g.exit) stop.exit_code = g.exit();
    g.stop = stop;
    if (!terminal) {
        g.phase = gate_phase::stopped;
        g.step = false;
    }
    return stop;
}

inline void view::form_preview(gate_state& g, control ctrl) {
    const auto& state = core_.state();
    if (g.pending && g.pending->epoch == g.token.epoch &&
        g.pending->issue_revision == g.issue_revision && g.pending->cycle == result_.cycles &&
        g.pending->ctrl.reset_n == ctrl.reset_n && g.pending->ctrl.boot_hold == ctrl.boot_hold &&
        g.pending->pc == state.pc) return;
    const bool fetch = ctrl.reset_n && !ctrl.boot_hold && !state.halted;
    std::optional<std::uint32_t> instruction;
    if (fetch) instruction = g.read(fetch_address(state.pc));
    const bool unreadable = fetch && !instruction;
    g.pending = preview{g.token.epoch, g.issue_revision, result_.cycles, ctrl, state.pc,
                        fetch, unreadable, unreadable ? issue{} : core_.prepare(instruction.value_or(0), ctrl)};
}

inline std::optional<debug::snapshot> view::prepare_gate() {
    auto& g = host_gate();
    require_quiescent();
    if (g.phase == gate_phase::terminal) {
        if (g.stop) return g.stop;
        const auto reason = !result_.error.empty() ? debug::stop_reason::failure :
                            result_.stopped ? debug::stop_reason::exit :
                            g.terminal_halts && g.settled.halted ? debug::stop_reason::target_halt :
                            debug::stop_reason::budget;
        return make_stop(g, reason, {}, true);
    }
    if (g.phase == gate_phase::stopped) return g.stop;
    if (g.phase == gate_phase::ready) {
        if (services_.stop_requested()) g.pending.reset();
        else if (core_.state().initialized && halt_requested_.exchange(false, std::memory_order_relaxed))
            return make_stop(g, debug::stop_reason::interrupt);
        return {};
    }
    if (g.phase != gate_phase::arrived && g.phase != gate_phase::armed)
        throw debug::error(debug::error_kind::busy, "CPU has not arrived at an unreleased gate");
    if (g.edge != result_.cycles || g.ticks != sc_core::sc_time_stamp().value())
        throw debug::error(debug::error_kind::busy, "CPU debug gate is outside its settled boundary");

    if (services_.stop_requested()) {
        g.pending.reset();
        g.phase = gate_phase::ready;
        return {};
    }
    const auto& state = core_.state();
    const auto ctrl = services_.controls(result_.cycles);
    const bool executable = state.initialized && ctrl.reset_n && !ctrl.boot_hold;
    if (state.halted && !g.reported_halt) {
        g.reported_halt = true;
        if (g.terminal_halts) g.phase = gate_phase::terminal;
        return make_stop(g, debug::stop_reason::target_halt, {}, g.terminal_halts);
    }
    if (executable && g.attach) {
        g.attach = false;
        return make_stop(g, debug::stop_reason::attach);
    }
    if (state.initialized && halt_requested_.exchange(false, std::memory_order_relaxed))
        return make_stop(g, debug::stop_reason::interrupt);

    if (g.phase == gate_phase::arrived && g.step)
        return make_stop(g, debug::stop_reason::step);

    if (executable && !state.halted && g.skip_execute_pc != state.pc) {
        for (const auto& p : g.points)
            if (p.kind == debug::point_kind::execute && p.address == state.pc)
                return make_stop(g, debug::stop_reason::execute, state.pc);
    }
    form_preview(g, ctrl);
    if (!g.skip_watch && !g.pending->unreadable && !g.pending->planned.difference_) {
        if (const auto match = watch_match(g.points, g.pending->planned.memory()))
            return make_stop(g, match->first, match->second);
    }
    g.phase = gate_phase::ready;
    return {};
}

inline std::optional<debug::snapshot> view::release_gate() {
    auto& g = host_gate();
    if (g.phase == gate_phase::terminal)
        throw debug::error(debug::error_kind::terminal, "CPU debug run is terminal");
    require_quiescent();
    // Reconsider an armed stop, including an edit that changed the instruction
    // or an interrupt received while parked. A new stop schedules no event.
    if (g.phase != gate_phase::armed && g.phase != gate_phase::ready)
        throw debug::error(debug::error_kind::busy, "CPU debug gate is not ready for release");
    if (auto stop = prepare_gate()) return stop;
    require_quiescent();
    g.phase = gate_phase::released;
    g.release.notify(sc_core::SC_ZERO_TIME);
    return {};
}

inline std::optional<issue> view::gated_issue() {
    auto& g = *gate_;
    g.phase = gate_phase::arrived;
    sc_core::sc_pause();
    wait(g.release);
    if (g.phase != gate_phase::released)
        throw std::logic_error("CPU debug release without owner admission");
    if (services_.stop_requested()) return {};
    if (!g.pending) throw std::logic_error("CPU debug release without an admitted preview");
    const auto admitted = *g.pending;
    g.pending.reset();
    g.skip_execute_pc.reset();
    g.skip_watch = false;
    g.phase = gate_phase::running;
    if (admitted.fetch) {
        if (admitted.unreadable) {
            ++result_.fetches;
            throw std::runtime_error("KALAM_DEBUG_FETCH_FAILED: pure IMEM read refused");
        }
        // The preview has no bus/accounting effects. Admit the real fetch once
        // to preserve the CPU and target traces/statistics, then use its issue.
        const auto word = transport(true, fetch_address(admitted.pc), 4, true, 0, admitted.cycle);
        if (word != admitted.planned.instruction())
            throw std::logic_error("KALAM_DEBUG_FETCH_CHANGED: IMEM changed after preview");
    }
    return admitted.planned;
}

inline void view::remember_settlement() {
    auto& g = *gate_;
    if (g.edge != result_.cycles) {
        const auto ctrl = services_.controls(result_.cycles - 1);
        const bool chip_reset = !ctrl.reset_n && g.previous_control.reset_n;
        const bool core_hold = ctrl.reset_n && ctrl.boot_hold && !g.previous_control.boot_hold;
        if (chip_reset || core_hold) {
            ++g.token.epoch;
            g.reported_halt = false;
        }
        g.previous_control = ctrl;
    }
    g.edge = result_.cycles;
    g.ticks = sc_core::sc_time_stamp().value();
    g.retired = result_.retired;
    g.settled = core_.state();
}
}
