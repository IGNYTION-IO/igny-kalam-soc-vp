// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : views.hpp
// Created     : 2026-11-14
// Description : Untimed and loosely timed SystemC views of the CPU.
// =============================================================================
#pragma once
#include <kalam/cpu/debug.hpp>
#include <kalam/adapters/sdk.hpp>
#include <kalam/ip/view.hpp>
#include <tlm_utils/simple_initiator_socket.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <limits>
#include <memory>
#include <thread>
#include <vector>
#include <optional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace kalam::cpu {
enum class rung { ut, lt };
class execution_services {
public:
    virtual ~execution_services() = default;
    virtual control controls(std::uint64_t cycle) const = 0;
    virtual void publish(std::uint64_t cycle, bool retire) = 0;
    virtual sc_core::sc_time period() const = 0;
    virtual std::uint64_t quantum_cycles() const = 0;
    virtual bool control_boundary(std::uint64_t cycle) const = 0;
    virtual bool cycle_barrier(std::uint64_t) const { return false; }
    virtual bool commit_barrier(const memory_request&) const = 0;
    virtual void settle(std::uint64_t edge) = 0;
    virtual bool stop_requested() const = 0;
};
struct run_result {
    std::uint64_t cycles = 0, retired = 0, eligible = 0, fetches = 0, reads = 0, writes = 0;
    bool done = false, stopped = false;
    std::string error;
};
class view : public sc_core::sc_module {
public:
    tlm_utils::simple_initiator_socket<view, 32> fetch{"fetch"}, data{"data"};
    cci::cci_param<std::string> abstraction;
    cci::cci_param<bool> trace_tx{"trace_tx", false};
    SC_HAS_PROCESS(view);
    view(sc_core::sc_module_name name, rung kind, execution_services& services)
        : sc_module(name), abstraction("abstraction", std::string(kind == rung::ut ? "ut" : "lt")),
          kind_(kind), services_(services) {
        ip::describe_param(abstraction, {"sim", "VP", "ut,lt", "model-only", "CPU execution view", "ut,lt; must match constructed view"});
        ip::describe_param(trace_tx, {"sim", "VP", "ut,lt", "model-only", "transaction trace", "false,true"});
        ip::describe_param(adder_view_, {"sim", "VP", "ut,lt", "model-only",
                                        "CPU adder implementation", "model,rtl,shadow"});
        ip::describe_param(comparator_view_, {"sim", "VP", "ut,lt", "model-only",
                                             "CPU branch comparator implementation", "model,rtl,shadow"});
        ip::describe_param(alu_view_, {"sim", "VP", "ut,lt", "model-only",
                                      "CPU ALU implementation", "model,rtl,shadow"});
        ip::describe_param(imm_gen_view_, {"sim", "VP", "ut,lt", "model-only",
                                          "CPU immediate generator implementation", "model,rtl,shadow"});
        ip::describe_param(pc_unit_view_, {"sim", "VP", "ut,lt", "model-only",
                                          "CPU program counter implementation", "model,rtl,shadow"});
        SC_THREAD(run);
    }
    // The composition owns the backends for the lifetime of this view.
    void bind_blocks(alu_adder_rtl* adder, br_cmp_rtl* comparator,
                     alu_rtl* alu = nullptr, imm_gen_rtl* imm_gen = nullptr,
                     pc_unit_rtl* pc_unit = nullptr) {
        if (sc_core::sc_get_status() != sc_core::SC_ELABORATION)
            throw std::logic_error("CPU blocks must be bound before elaboration ends");
        adder_backend_ = adder;
        comparator_backend_ = comparator;
        alu_backend_ = alu;
        imm_gen_backend_ = imm_gen;
        pc_unit_backend_ = pc_unit;
    }
    void run_cycles(std::uint64_t n) {
        if (sc_core::sc_is_running() || started_ || n == 0) throw std::logic_error("CPU budget must be positive and set before simulation");
        budget_ = n;
    }
    void set_trace_stream(std::ostream* stream) {
        if (started_) throw std::logic_error("trace stream must be set before simulation");
        trace_ = stream;
    }
    const run_result& result() const { return result_; }
    const architectural_state& state() const { return core_.state(); }
    std::optional<std::uint32_t> rtl_halt_pc() const { return rtl_halt_pc_; }
    void require_debugger_view() {
        const auto& selected = pc_unit_view_.get_value();
        if (selected != "model")
            throw std::invalid_argument("debugger unavailable with " + std::string(pc_unit_view_.name()) +
                                        "=" + selected);
        debugger_admitted_ = true;
    }
    // The owner executor supplies a pure, aligned IMEM reader and optional
    // EXIT code reader. It owns SystemC start/drain/settle and all methods
    // except request_halt_all(), whose lifetime it must also protect.
    using instruction_reader = std::function<std::optional<std::uint32_t>(std::uint32_t)>;
    using exit_reader = std::function<std::uint32_t()>;
    void enable_debug_gate(instruction_reader, bool stop_on_attach = false, exit_reader = {});
    void set_terminal_halts(bool enabled);
    std::optional<debug::arrival> at_gate() const;
    std::optional<debug::snapshot> prepare_gate();
    std::optional<debug::snapshot> release_gate();
    debug::snapshot inspect() const;
    debug::snapshot write_registers(debug::token, const debug::register_file&);
    debug::token insert_point(debug::token, debug::point);
    debug::token remove_point(debug::token, debug::point);
    debug::token invalidate_preview(debug::token, bool image_replaced = false);
    void resume(debug::token, debug::run_mode, std::optional<std::uint64_t> pc = {});
    void request_halt_all() noexcept { halt_requested_.store(true, std::memory_order_relaxed); }
private:
    enum class gate_phase { running, arrived, ready, stopped, armed, released, terminal };
    struct preview {
        std::uint64_t epoch, issue_revision, cycle;
        control ctrl;
        std::uint32_t pc;
        bool fetch, unreadable;
        issue planned;
    };
    struct gate_state {
        instruction_reader read;
        exit_reader exit;
        std::thread::id owner;
        sc_core::sc_event release{"debug_release"};
        gate_phase phase = gate_phase::running;
        debug::token token{};
        std::uint64_t issue_revision = 0, edge = 0, ticks = 0, retired = 0;
        architectural_state settled{};
        std::optional<preview> pending;
        std::optional<debug::snapshot> stop;
        std::vector<debug::point> points;
        std::optional<std::uint32_t> skip_execute_pc;
        control previous_control{};
        bool attach = false, step = false, skip_watch = false, reported_halt = false;
        bool terminal_halts = false;
    };
    std::unique_ptr<gate_state> gate_;
    std::atomic<bool> halt_requested_{false};
    gate_state& host_gate() const;
    gate_state& stopped_gate(debug::token) const;
    static void require_quiescent();
    static void require_editable(control, const architectural_state&);
    static void validate_point(debug::point);
    static std::optional<std::pair<debug::stop_reason, std::uint32_t>>
        watch_match(const std::vector<debug::point>&, const memory_request&);
    void discard_preview(gate_state&);
    debug::snapshot make_stop(gate_state&, debug::stop_reason,
                              std::optional<std::uint32_t> = {}, bool terminal = false);
    void form_preview(gate_state&, control);
    std::optional<issue> gated_issue();
    void remember_settlement();
    rung kind_;
    execution_services& services_;
    iss core_;
    cci::cci_param<std::string> adder_view_{"core.alu_adder.view", "model"};
    cci::cci_param<std::string> comparator_view_{"core.br_cmp.view", "model"};
    alu_adder_rtl* adder_backend_ = nullptr;
    br_cmp_rtl* comparator_backend_ = nullptr;
    cci::cci_param<std::string> alu_view_{"core.alu.view", "model"};
    cci::cci_param<std::string> imm_gen_view_{"core.imm_gen.view", "model"};
    alu_rtl* alu_backend_ = nullptr;
    imm_gen_rtl* imm_gen_backend_ = nullptr;
    cci::cci_param<std::string> pc_unit_view_{"core.pc_unit.view", "model"};
    pc_unit_rtl* pc_unit_backend_ = nullptr;
    std::optional<std::uint32_t> rtl_halt_pc_;
    run_result result_;
    std::uint64_t budget_ = 0;
    bool started_ = false;
    bool debugger_admitted_ = false;
    std::ostream* trace_ = nullptr;
    static block_view select_block(const std::string& name, const std::string& value, bool available) {
        if (value == "model") return block_view::model;
        if (value != "rtl" && value != "shadow")
            throw std::invalid_argument("invalid CPU block view " + name + "=" + value);
        if (!available) throw std::invalid_argument("CPU block view requires RTL: " + name);
        return value == "rtl" ? block_view::rtl : block_view::shadow;
    }
    void end_of_elaboration() override {
        adapters::require_admitted_runtime();
        if (debugger_admitted_) require_debugger_view();
        const std::string expected = kind_ == rung::ut ? "ut" : "lt";
        if (abstraction.get_value() != expected) throw std::invalid_argument("CPU abstraction must match constructed " + expected + " view");
        if (budget_ == 0) throw std::invalid_argument("CPU run budget is required");
        const auto adder = select_block(adder_view_.name(), adder_view_.get_value(), adder_backend_);
        const auto comparator = select_block(comparator_view_.name(), comparator_view_.get_value(), comparator_backend_);
        if (adder != block_view::model) core_.adder_ = adder_backend_;
        if (comparator != block_view::model) core_.comparator_ = comparator_backend_;
        core_.shadow_adder_ = adder == block_view::shadow;
        core_.shadow_comparator_ = comparator == block_view::shadow;
        const auto alu = select_block(alu_view_.name(), alu_view_.get_value(), alu_backend_);
        const auto imm_gen = select_block(imm_gen_view_.name(), imm_gen_view_.get_value(), imm_gen_backend_);
        if (alu != block_view::model) core_.alu_ = alu_backend_;
        if (imm_gen != block_view::model) core_.imm_gen_ = imm_gen_backend_;
        core_.shadow_alu_ = alu == block_view::shadow;
        core_.shadow_imm_gen_ = imm_gen == block_view::shadow;
        adder_view_.lock(); comparator_view_.lock();
        alu_view_.lock(); imm_gen_view_.lock();
        const auto pc_unit = select_block(pc_unit_view_.name(), pc_unit_view_.get_value(), pc_unit_backend_);
        if (pc_unit != block_view::model) core_.pc_unit_ = pc_unit_backend_;
        core_.shadow_pc_unit_ = pc_unit == block_view::shadow;
        pc_unit_view_.lock();
        abstraction.lock(); trace_tx.lock();
    }
    sc_core::sc_time edge_time(std::uint64_t edge) const {
        const auto ticks = services_.period().value();
        if (!ticks || edge > std::numeric_limits<std::uint64_t>::max() / ticks)
            throw std::overflow_error("CPU edge time overflow");
        return sc_core::sc_time::from_value(edge * ticks);
    }
    sc_core::sc_time delay_at(std::uint64_t cycle) const {
        if (kind_ == rung::ut) return sc_core::SC_ZERO_TIME;
        const auto time = edge_time(cycle);
        if (time < sc_core::sc_time_stamp()) throw std::logic_error("CPU local time behind kernel");
        return time - sc_core::sc_time_stamp();
    }
    std::uint32_t transport(bool instruction, std::uint32_t address, unsigned width,
                            bool read, std::uint32_t value, std::uint64_t cycle) {
        unsigned char bytes[4]{}, enables[4]{TLM_BYTE_ENABLED, TLM_BYTE_ENABLED, TLM_BYTE_ENABLED, TLM_BYTE_ENABLED};
        for (unsigned i = 0; i < width; ++i) bytes[i] = value >> (8 * i);
        // A stack extension belongs to the initiator. Detach before payload destruction.
        struct transaction {
            kalam::access_status status;
            tlm::tlm_generic_payload gp;
            transaction() { gp.set_extension(&status); }
            ~transaction() { gp.clear_extension<kalam::access_status>(); }
        } tx;
        auto& gp = tx.gp;
        gp.set_command(read ? tlm::TLM_READ_COMMAND : tlm::TLM_WRITE_COMMAND);
        gp.set_address(address); gp.set_data_ptr(bytes); gp.set_data_length(width);
        gp.set_streaming_width(width); gp.set_byte_enable_ptr(enables); gp.set_byte_enable_length(width);
        gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE); gp.set_dmi_allowed(false);
        auto delay = delay_at(cycle);
        const auto before_delay = delay, before_time = sc_core::sc_time_stamp();
        if (instruction) { ++result_.fetches; fetch->b_transport(gp, delay); }
        else if (read) { ++result_.reads; data->b_transport(gp, delay); }
        else { ++result_.writes; data->b_transport(gp, delay); }
        if (delay != before_delay || sc_core::sc_time_stamp() != before_time)
            throw std::runtime_error("KALAM_TRANSPORT_LATENCY: no-handshake target changed time/delay");
        const bool typed_ok = tx.status.result == kalam::access_status::category::ok ||
                              tx.status.result == kalam::access_status::category::hole;
        if (gp.get_response_status() != tlm::TLM_OK_RESPONSE || !typed_ok) {
            std::ostringstream s;
            s << "KALAM_ACCESS_FAILED " << (instruction ? "fetch" : "data") << " cycle=" << cycle
              << " address=" << address << " tlm=" << gp.get_response_string()
              << " category=" << static_cast<unsigned>(tx.status.result)
              << " code=" << tx.status.code << " question=" << tx.status.question;
            throw std::runtime_error(s.str());
        }
        if (trace_tx.get_value() && trace_) {
            *trace_ << name() << " rung=" << abstraction.get_value() << " cycle=" << cycle
                    << " port=" << (instruction ? "fetch" : "data") << " address=" << address
                    << " width=" << width << " read=" << read << '\n';
        }
        value = 0;
        for (unsigned i = 0; i < width; ++i) value |= std::uint32_t(bytes[i]) << (8 * i);
        return value;
    }
    void synchronize() {
        if (kind_ == rung::lt) {
            const auto time = edge_time(result_.cycles);
            if (time < sc_core::sc_time_stamp()) throw std::logic_error("CPU missed synchronization edge");
            if (time > sc_core::sc_time_stamp()) wait(time - sc_core::sc_time_stamp());
        }
        // Waiting first permits real inputs inside a one-cycle quantum to reach the IP.
        services_.settle(result_.cycles);
        if (gate_) remember_settlement();
    }
    void run() {
        started_ = true;
        try {
            while (result_.cycles < budget_ && !services_.stop_requested()) {
                const auto cycle = result_.cycles;
                if (services_.cycle_barrier(cycle)) synchronize();
                const auto ctrl = services_.controls(cycle);
                const auto prepared = [&]() -> std::optional<issue> {
                    if (gate_) return gated_issue();
                    std::uint32_t instruction = 0;
                    if (ctrl.reset_n && !ctrl.boot_hold && !core_.state().halted)
                        instruction = transport(true, fetch_address(core_.state().pc), 4, true, 0, cycle);
                    return core_.prepare(instruction, ctrl);
                }();
                if (!prepared) break;
                const auto& planned = *prepared;
                planned.check_shadow(cycle);
                // Retirement is known from legal encoding/alignment, independent of load data.
                // A transport failure aborts before observers may consume the closing edge.
                services_.publish(cycle, planned.retires());
                const auto& request = planned.memory();
                std::optional<std::uint32_t> word;
                if (request.operation != memory_op::none) {
                    const unsigned shift = (request.address & 3) * 8;
                    const auto value = transport(false, request.address, request.width,
                        request.operation == memory_op::load, request.wdata >> shift, cycle);
                    if (request.operation == memory_op::load) word = value << shift;
                }
                const auto edge = core_.commit(core_.resolve(planned, word));
                ++result_.cycles;
                result_.retired += edge.retired;
                result_.eligible += edge.clock_eligible;
                if (core_.pc_unit_ && planned.cause() != halt_reason::none) rtl_halt_pc_ = edge.pc_before;
                if (edge.difference || kind_ == rung::ut || result_.cycles % services_.quantum_cycles() == 0 ||
                    services_.control_boundary(result_.cycles) || services_.commit_barrier(request) ||
                    result_.cycles == budget_ || services_.stop_requested()) synchronize();
                if (edge.difference) edge.difference->report(cycle, edge.shadow_pc);
            }
            result_.stopped = services_.stop_requested();
            result_.done = true;
            // The platform may have autonomous IP wakeups after a bounded CPU run.
            if (gate_) {
                gate_->phase = gate_phase::terminal;
                sc_core::sc_pause();
            } else if (result_.stopped) sc_core::sc_stop();
            else sc_core::sc_pause();
        } catch (const sc_core::sc_unwind_exception&) {
            // Kernel process cancellation must propagate; swallowing it is SystemC F539.
            throw;
        } catch (const std::exception& e) {
            result_.error = e.what(); result_.done = true;
            // Do not drain the failed instruction's prospective retirement/effects.
            if (gate_) {
                gate_->phase = gate_phase::terminal;
                sc_core::sc_pause();
            } else sc_core::sc_stop();
        }
    }
};
}

#include <kalam/cpu/detail/debug_gate.inl>
