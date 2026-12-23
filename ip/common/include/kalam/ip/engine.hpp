// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : engine.hpp
// Created     : 2026-11-14
// Description : Edge engine shared by every IP view.
// =============================================================================
// The edge engine shared by every IP view (Kalam IP contract 3).
//
// One functional core per IP computes the next state F(S_{k-1}, I_k, C_k, P_{k-1}) for each
// rising edge k. The engine owns everything about *when* F runs and what it consumes:
//   - every observer calls advance_to(cycle) first; advance_to is idempotent and monotone;
//   - inputs are the last value set strictly before the edge time;
//   - a bus access in cycle c becomes a write plan or read receipt consumed at edge c+1;
//   - reset applies at edge k iff ctrl(k-1).rst_n == 0; plans due at a reset edge are cancelled;
//   - device-visible outputs leave as immutable time-stamped records, never as current state.
// The engine is plain C++: no SystemC, no time type, no TLM. Views add those.
#pragma once
#include <kalam/ip/control.hpp>
#include <kalam/ip/faults.hpp>
#include <kalam/regs/bank.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kalam::ip {

// One device-visible value change, produced by F at `edge`. Immutable once emitted.
struct output_record {
    std::uint64_t edge;
    std::uint32_t port;
    std::uint32_t value;
    std::uint64_t epoch;
    bool operator==(const output_record& o) const {
        return edge == o.edge && port == o.port && value == o.value && epoch == o.epoch;
    }
};

class output_sink {
public:
    virtual void emit(std::uint32_t port, std::uint32_t value) = 0;

protected:
    ~output_sink() = default;
};

// What F receives for one edge.
struct edge_input {
    std::uint64_t edge;
    ctrl_state ctrl;                   // ctrl(edge - 1)
    const std::uint32_t* inputs;       // I_k, one value per input port
    std::size_t input_count;
    const regs::write_plan* plan;      // due at this edge; null if none (always null at reset)
    const regs::read_receipt* receipt; // due at this edge; null if none (always null at reset)
};

// What an access at an offset means (contract 3, C1.4 to C1.6): a peripheral's register bank, or
// a memory's storage array. The engine owns *when* an access happens and what it consumes; the map
// owns what it means. Entry ids are the map's own: register ids, or word indices for a memory.
class access_map {
public:
    // ok with an entry id, hole (MAP-06), subword (MAP-03) or contract (malformed).
    virtual regs::decode_result decode(regs::op, std::uint32_t offset, unsigned length,
                                       std::uint8_t enables) const = 0;
    // The bytes a normal read returns: the byte at offset + i in bits 8i+7..8i.
    virtual regs::read_result read(regs::reg_id, std::uint32_t offset, unsigned length) const = 0;
    // The same for a debug read; not ok when a debug read transfers nothing (a WO register).
    virtual regs::read_result debug_read(regs::reg_id, std::uint32_t offset,
                                         unsigned length) const = 0;
    virtual bool has_read_effect(regs::reg_id) const = 0;
    virtual regs::read_receipt make_receipt(regs::reg_id, std::uint64_t epoch,
                                            std::uint64_t edge) const = 0;
    // The plan a normal write stages for `edge`; `wdata` is packed like a read's bytes.
    virtual regs::write_plan plan_write(regs::reg_id, std::uint32_t offset, unsigned length,
                                        std::uint8_t enables, std::uint32_t wdata,
                                        std::uint64_t epoch, std::uint64_t edge) const = 0;
    // True for the memories only: their debug writes are the boot backdoor (C1.6, R6).
    virtual bool accepts_debug_write() const = 0;
    // Apply a decoded debug write now. The engine calls it only inside the backdoor window.
    virtual void debug_write(regs::reg_id, std::uint32_t offset, unsigned length,
                             std::uint8_t enables, std::uint32_t wdata) = 0;
    // Named entries for statistics and trace: the registers, or none. Null for an unnamed id.
    virtual std::size_t entry_count() const = 0;
    virtual const char* entry_name(regs::reg_id) const = 0;

protected:
    ~access_map() = default;
};

// The functional core as the engine sees it. It knows no clock, time, CPU, address or neighbour.
class clocked_core {
public:
    virtual access_map& bus() = 0;
    virtual const access_map& bus() const = 0;
    virtual std::size_t input_count() const = 0;
    // F for one edge. When ctrl.rst_n is false it must produce the reset state and nothing else.
    virtual void step(const edge_input&, output_sink&) = 0;
    // The closed form for n further edges with ctrl.rst_n true, no plan and constant inputs,
    // none of which changes a device-visible output. It must equal n calls of step().
    virtual void advance_idle(std::uint64_t n, const ctrl_state&, const std::uint32_t* inputs) = 0;
    // n further reset edges straight after a step() with ctrl.rst_n false: the reset state holds,
    // so the engine does not call step() for them. A core that numbers its edges counts them here.
    virtual void hold_reset(std::uint64_t /*n*/) {}
    // The earliest edge after `applied` at which F changes a device-visible output without a bus
    // access, or nothing.
    virtual std::optional<std::uint64_t> next_output_edge(std::uint64_t applied) const = 0;
    // Before the first reset edge (contract R2): emit the output values the reset state implies,
    // so no device sees an undriven port. This is not chip behaviour and changes no flop.
    virtual void power_on(output_sink&) = 0;

protected:
    ~clocked_core() = default;
};

class register_core;

// The register bank as an access map: every peripheral's (contract 3, C1.4, C1.5').
class register_map final : public access_map {
    register_core& core_;

public:
    explicit register_map(register_core& core) : core_(core) {}
    regs::decode_result decode(regs::op, std::uint32_t offset, unsigned length,
                               std::uint8_t enables) const override;
    regs::read_result read(regs::reg_id, std::uint32_t offset, unsigned length) const override;
    regs::read_result debug_read(regs::reg_id, std::uint32_t offset,
                                 unsigned length) const override;
    bool has_read_effect(regs::reg_id) const override;
    regs::read_receipt make_receipt(regs::reg_id, std::uint64_t epoch,
                                    std::uint64_t edge) const override;
    regs::write_plan plan_write(regs::reg_id, std::uint32_t offset, unsigned length,
                                std::uint8_t enables, std::uint32_t wdata, std::uint64_t epoch,
                                std::uint64_t edge) const override;
    bool accepts_debug_write() const override { return false; }
    void debug_write(regs::reg_id, std::uint32_t, unsigned, std::uint8_t,
                     std::uint32_t) override;
    std::size_t entry_count() const override;
    const char* entry_name(regs::reg_id) const override;
};

// A peripheral's core: it owns its register bank and implements the bank's hooks.
class register_core : public clocked_core, public regs::bank_hooks {
    register_map map_{*this};

public:
    virtual regs::bank& registers() = 0;
    virtual const regs::bank& registers() const = 0;
    access_map& bus() final { return map_; }
    const access_map& bus() const final { return map_; }

protected:
    ~register_core() = default;
};

enum class severity : std::uint8_t { info, error };

// The view's side of the engine: record delivery and diagnostics.
class engine_observer {
public:
    virtual void deliver(const output_record&) = 0;
    virtual void diagnostic(severity, const char* code, const std::string& message) = 0;

protected:
    ~engine_observer() = default;
};

enum class access_outcome : std::uint8_t {
    ok,                 // includes RO writes ignored and WO reads of zero (Spec v1.2.1 section 3)
    hole,               // MAP-06: success, read 0, write ignored
    undefined_subword,  // MAP-03: undefined by the specification
    blocked,            // depends on a point the specification leaves open
    initiator_contract, // the initiator broke the bus contract
    model_fault         // the VP is inconsistent
};

struct access_result {
    access_outcome outcome = access_outcome::ok;
    std::uint32_t rdata = 0;
    regs::reg_id id = regs::invalid_id;
    const char* code = nullptr;
    const char* question = nullptr;
};

struct debug_result {
    bool transferred = false; // false: zero bytes transferred
    std::uint32_t value = 0;
};

// The classification of a normal access by the shared control frame (contract 3, K2).
enum class admission : std::uint8_t {
    refused_unready,    // (a) before the first reset edge
    refused_reset,      // (a) reset already applied and still asserted
    refused_hold,       // (a) boot_hold already applied and still asserted
    first_reset_cycle,  // (b) admitted; reset cancels it at its edge
    first_hold_cycle,   // (b') admitted and committed normally
    running             // (c)
};

struct engine_stats {
    std::uint64_t reads = 0, writes = 0, holes = 0, undefined_accesses = 0, blocked_accesses = 0,
                  contract_errors = 0, model_faults = 0, reset_cancels = 0, input_skew = 0,
                  records = 0, reset_edges = 0;
    std::vector<std::uint64_t> register_reads, register_writes;
};

class engine {
public:
    struct pending {
        bool is_write = false;
        regs::write_plan plan{};
        regs::read_receipt receipt{};
        std::uint64_t edge = 0, epoch = 0, admitted_cycle = 0;
        ctrl_state admitted_prev{}, admitted_now{};
        bool reset_case = false;
    };

    // `period` is the number of time ticks per clock; edge k is at time k * period.
    engine(std::string instance, clocked_core& core, const control_frame& frame, fault_sink& faults,
           engine_observer& observer, std::uint64_t period);

    // A device input change at `time` ticks. Recorded, never applied directly.
    void record_input(std::uint32_t port, std::uint64_t time, std::uint32_t value);
    // Forget the input's recorded changes at `time` or later: what made them no longer will. Record
    // the input's new value next. An edge already applied is not applied again.
    void drop_inputs(std::uint32_t port, std::uint64_t time);

    // Apply every edge up to and including edge `cycle`. Returns false on a model fault.
    bool advance_to(std::uint64_t cycle);

    access_result access(regs::op operation, std::uint32_t offset, unsigned length,
                         std::uint8_t byte_enables, std::uint32_t wdata, std::uint64_t cycle);
    debug_result debug_read(std::uint32_t offset, unsigned length, std::uint8_t byte_enables,
                            std::uint64_t cycle);
    // Peripheral debug writes are refused (zero bytes) and reported as initiator-contract.
    void debug_write_refused(std::uint64_t cycle);
    bool accepts_debug_write() const { return core_.bus().accepts_debug_write(); }
    // A memory's boot backdoor (contract C1.6, R6, R8 g): applied now, and only while the
    // synchronised boot_hold is applied and reset is not, in both ctrl(c-1) and ctrl(c). Anything
    // else transfers nothing and is reported as initiator-contract.
    bool debug_write(std::uint32_t offset, unsigned length, std::uint8_t byte_enables,
                     std::uint32_t wdata, std::uint64_t cycle);
    bool backdoor_window(std::uint64_t cycle) const;
    // A read on a port outside KSB (the IMEM fetch port, MEM-01): the state after edge `cycle`,
    // with no admission, plan or side effect. It needs the control frame only through cycle - 1.
    // The caller's byte enables reach the map's decode unchanged, so the port's own shape rule
    // applies to what the initiator actually sent.
    access_result port_read(std::uint32_t offset, unsigned length, std::uint8_t byte_enables,
                            std::uint64_t cycle);

    // Earliest edge the view must reach without waiting for another access: a pending plan or
    // receipt, an autonomous output change, or a control boundary (a reset may change outputs).
    std::optional<std::uint64_t> next_deadline() const;
    // Emit the pre-reset output records (edge 0, epoch 0). Views call it once, before time runs.
    void power_on();

    std::uint64_t applied() const { return applied_; }
    std::uint64_t epoch() const { return epoch_; }
    std::uint64_t period() const { return period_; }
    bool ready() const { return reset_seen_; }
    const engine_stats& stats() const { return stats_; }
    const std::string& instance() const { return instance_; }
    const clocked_core& core() const { return core_; }
    admission classify(std::uint64_t cycle) const;

    // A fault found by a view (payload shape, negative delivery delay): counted and routed here.
    void report_fault(fault_kind k, const char* code, const std::string& detail,
                      std::uint64_t cycle) {
        raise(k, code, detail, cycle);
    }

    // Test-only fault injection (negative tests i and j): install a pending operation as if it
    // had been admitted, bypassing admission.
    void inject_pending_for_test(const pending& p) { pending_ = p; }

private:
    class stamping_sink;

    std::string instance_;
    clocked_core& core_;
    const control_frame& frame_;
    fault_sink& faults_;
    engine_observer& observer_;
    std::uint64_t period_;
    std::uint64_t applied_ = 0, epoch_ = 0;
    bool reset_seen_ = false;
    bool powered_ = false;
    std::optional<std::uint64_t> last_access_cycle_;
    std::optional<pending> pending_;
    std::vector<std::vector<std::pair<std::uint64_t, std::uint32_t>>> inputs_;
    bool skew_reported_ = false;
    engine_stats stats_;

    std::uint32_t sample(std::size_t port, std::uint64_t edge) const;
    std::uint64_t next_input_change_edge(std::uint64_t edge) const;
    std::optional<std::uint64_t> next_control_edge() const;
    void step_one(std::uint64_t k, const ctrl_state& ctrl);
    void prune_inputs();
    void raise(fault_kind, const char* code, const std::string& detail, std::uint64_t cycle);
    access_result refuse(fault_kind, const char* code, const std::string& detail,
                         std::uint64_t cycle);
};

} // namespace kalam::ip
