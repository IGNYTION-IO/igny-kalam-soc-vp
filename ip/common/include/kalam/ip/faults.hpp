// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : faults.hpp
// Created     : 2026-11-14
// Description : Sticky typed fault route from an IP to the platform.
// =============================================================================
// Sticky typed fault route. A fault reaches the platform even when no bus payload is live
// (for example one raised from a wake-up callback) and even when report actions are ignored.
#pragma once
#include <cstdint>
#include <optional>
#include <string>

namespace kalam::ip {

enum class fault_kind : std::uint8_t {
    initiator_contract, // an initiator broke the bus contract (KSB-04, access before reset, ...)
    model_fault         // the VP itself is inconsistent (stale epoch, frame mismatch, ...)
};

inline const char* to_string(fault_kind k) {
    return k == fault_kind::initiator_contract ? "initiator-contract" : "model-fault";
}

struct fault_record {
    fault_kind kind;
    std::string instance;
    std::string code;   // short machine-readable cause
    std::string detail; // human-readable explanation
    std::uint64_t cycle;
};

// The platform owns the sink and wires it into every IP view. It reads it at every settle
// and at the end of the run, before it decides the outcome. Both kinds map to CONTRACT.
class fault_sink {
public:
    virtual void fault(const fault_record&) = 0;

protected:
    ~fault_sink() = default;
};

// Keeps the first fault in full and counts the rest.
class sticky_fault_sink final : public fault_sink {
    std::optional<fault_record> first_;
    std::uint64_t count_ = 0;

public:
    void fault(const fault_record& r) override {
        if (!first_) first_ = r;
        ++count_;
    }
    bool empty() const { return count_ == 0; }
    std::uint64_t count() const { return count_; }
    const std::optional<fault_record>& first() const { return first_; }
};

} // namespace kalam::ip
