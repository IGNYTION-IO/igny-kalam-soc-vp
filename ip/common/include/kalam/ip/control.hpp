// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : control.hpp
// Created     : 2026-11-14
// Description : Synchronised chip controls as one edge-indexed frame.
// =============================================================================
// Synchronised chip controls as one edge-indexed frame shared by every observer.
// Spec v1.2.1 RST-01 (one chip-level reset synchroniser), RST-02 (boot_hold synchroniser).
#pragma once
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace kalam::ip {

// The synchronised controls during one cycle. Cycle c runs from edge c to edge c+1.
// At edge k, an IP's next-state function reads ctrl(k-1): reset applies iff its rst_n is 0.
struct ctrl_state {
    bool rst_n = false;     // synchronised reset; false means asserted
    bool boot_hold = false; // synchronised boot_hold; true means asserted
    bool retire = false;    // retirement intent of the instruction that closes this cycle
    bool operator==(const ctrl_state& o) const {
        return rst_n == o.rst_n && boot_hold == o.boot_hold && retire == o.retire;
    }
    bool operator!=(const ctrl_state& o) const { return !(*this == o); }
};

inline constexpr std::uint64_t no_cycle = std::numeric_limits<std::uint64_t>::max();

// Immutable, edge-indexed control snapshots. The platform publishes ctrl(c) before any
// observer can advance to edge c+1. A published snapshot never changes.
class control_frame {
public:
    virtual bool published(std::uint64_t cycle) const = 0;
    virtual ctrl_state at(std::uint64_t cycle) const = 0;
    // Last cycle >= `cycle` whose snapshot equals ctrl(cycle), within the published range.
    virtual std::uint64_t constant_through(std::uint64_t cycle) const = 0;

protected:
    ~control_frame() = default;
};

// A frame defined by change points. Tests and the UT views use it; a platform may too.
// Writing a cycle that has already been read is refused, so published history stays immutable.
class scripted_control final : public control_frame {
    std::vector<std::pair<std::uint64_t, ctrl_state>> changes_;
    std::uint64_t horizon_;
    mutable std::uint64_t highest_read_ = 0;
    mutable bool any_read_ = false;

    std::size_t index_for(std::uint64_t cycle) const {
        if (cycle < changes_.front().first)
            throw std::logic_error("control snapshot no longer kept");
        std::size_t i = 0;
        for (std::size_t j = 0; j < changes_.size() && changes_[j].first <= cycle; ++j) i = j;
        return i;
    }

public:
    explicit scripted_control(ctrl_state initial, std::uint64_t horizon = no_cycle - 1)
        : changes_{{0, initial}}, horizon_(horizon) {}

    // ctrl(c) = s for every c >= cycle, until a later change.
    void set_from(std::uint64_t cycle, ctrl_state s) {
        if (cycle <= changes_.back().first)
            throw std::logic_error("control changes must be in increasing cycle order");
        if (any_read_ && cycle <= highest_read_)
            throw std::logic_error("control change behind a cycle already observed");
        changes_.emplace_back(cycle, s);
    }
    void publish_through(std::uint64_t cycle) {
        if (any_read_ && cycle < highest_read_) throw std::logic_error("horizon moved backwards");
        horizon_ = cycle;
    }
    std::uint64_t horizon() const { return horizon_; }
    // Drops the changes that only cycles before `cycle` can see, for an owner that no longer
    // reads them. Every later cycle reads as before; reading a dropped one is refused.
    void forget_before(std::uint64_t cycle) {
        const auto kept = static_cast<std::ptrdiff_t>(index_for(cycle));
        changes_.erase(changes_.begin(), changes_.begin() + kept);
    }
    // Changes kept. A lookup walks them from the oldest, so this bounds its work.
    std::size_t changes() const { return changes_.size(); }

    bool published(std::uint64_t cycle) const override { return cycle <= horizon_; }
    ctrl_state at(std::uint64_t cycle) const override {
        if (!published(cycle)) throw std::logic_error("control snapshot not published");
        if (!any_read_ || cycle > highest_read_) highest_read_ = cycle;
        any_read_ = true;
        return changes_[index_for(cycle)].second;
    }
    std::uint64_t constant_through(std::uint64_t cycle) const override {
        const auto i = index_for(cycle);
        std::uint64_t last = i + 1 < changes_.size() ? changes_[i + 1].first - 1 : horizon_;
        if (last > horizon_) last = horizon_;
        at(last); // observing the range freezes it
        return last;
    }
};

} // namespace kalam::ip
