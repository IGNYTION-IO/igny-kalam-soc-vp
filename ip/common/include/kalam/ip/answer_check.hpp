// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : answer_check.hpp
// Created     : 2026-12-15
// Description : Check of a byte answered at its start against the pin it stands for.
// =============================================================================
// A device that works on the clock, on a bus where a whole byte is one call, must answer before its
// own edges have run. These two classes let it check that answer afterwards: the core records the
// level it drives on its pin, and the view compares each answered bit with the level in the cycle
// the bus master samples. Nothing here knows why the two could differ, so no cause is missed.
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace kalam::ip {

// The level one pin was driven to, by edge: its last `depth` changes.
class pin_history {
public:
    static constexpr std::size_t depth = 64;
    // `level` holds until the first change.
    explicit pin_history(bool level) : before_(level) {}
    // The level from `edge` on. Edges come in order.
    void record(std::uint64_t edge, bool level) {
        if (level == (changes_.empty() ? before_ : changes_.back().second)) return;
        changes_.emplace_back(edge, level);
        if (changes_.size() > depth) {
            changes_.pop_front();
            forgotten_ = true;
        }
    }
    // The level in `cycle`, which must not be ahead of the edges recorded; nothing when the record no
    // longer reaches that far back.
    std::optional<bool> in(std::uint64_t cycle) const {
        for (auto c = changes_.rbegin(); c != changes_.rend(); ++c)
            if (c->first <= cycle) return c->second;
        if (forgotten_) return std::nullopt;
        return before_;
    }

private:
    bool before_;
    bool forgotten_ = false;
    std::deque<std::pair<std::uint64_t, bool>> changes_;
};

// One bit of an answer: the level the bus master was told for its sample in `cycle`, which it uses on
// edge `used`.
struct answered_bit {
    std::uint64_t cycle;
    std::uint64_t used;
    bool level;
};

// The answers given and not yet checked to the end.
class answer_check {
public:
    // One command's answer, in cycle order.
    void add(std::vector<answered_bit> answer) { open_.push_back(std::move(answer)); }
    // The bus master uses no sample from `edge` on: it was reset.
    void forget_from(std::uint64_t edge) {
        for (auto& a : open_)
            while (!a.empty() && a.back().used >= edge) a.pop_back();
    }
    // Compare every sample used up to edge `applied`. `wrong(bit)` is called once for each answer that
    // differs, with its first bit that does; a level the history no longer holds differs.
    template <typename Wrong>
    void check(std::uint64_t applied, const pin_history& pin, Wrong&& wrong) {
        std::vector<std::vector<answered_bit>> open;
        for (const auto& a : open_) {
            std::size_t i = 0;
            while (i < a.size() && a[i].used <= applied && pin.in(a[i].cycle) == a[i].level) ++i;
            if (i == a.size()) continue;
            if (a[i].used <= applied) wrong(a[i]);
            else open.emplace_back(a.begin() + static_cast<std::ptrdiff_t>(i), a.end());
        }
        open_ = std::move(open);
    }

private:
    std::vector<std::vector<answered_bit>> open_;
};

} // namespace kalam::ip
