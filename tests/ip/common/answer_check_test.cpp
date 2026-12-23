// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : answer_check_test.cpp
// Created     : 2026-12-15
// Description : Tests for the check of a bus answer against the pin.
// =============================================================================
// A pin's recorded levels by cycle, and the comparison of an answer given early with them.
#include "check.hpp"

#include <kalam/ip/answer_check.hpp>

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

using namespace kalam::ip;

namespace {
// The bits reported wrong by one check, as (cycle, level told).
std::vector<std::pair<std::uint64_t, bool>> wrong(answer_check& c, std::uint64_t applied,
                                                  const pin_history& pin) {
    std::vector<std::pair<std::uint64_t, bool>> v;
    c.check(applied, pin, [&](const answered_bit& b) { v.emplace_back(b.cycle, b.level); });
    return v;
}
using bits = std::vector<std::pair<std::uint64_t, bool>>;
// A sample taken in `cycle` and used 3 edges later.
answered_bit told(std::uint64_t cycle, bool level) { return {cycle, cycle + 3, level}; }
} // namespace

TEST_CASE("a pin reads its first level until a change, and each level from its edge to the next") {
    pin_history pin(false);
    CHECK(pin.in(0) == std::optional<bool>(false));
    pin.record(5, true);
    pin.record(6, true); // no change
    pin.record(9, false);
    CHECK(pin.in(4) == std::optional<bool>(false));
    CHECK(pin.in(5) == std::optional<bool>(true));
    CHECK(pin.in(8) == std::optional<bool>(true));
    CHECK(pin.in(9) == std::optional<bool>(false));
    CHECK(pin.in(1000) == std::optional<bool>(false));
}

TEST_CASE("a pin keeps its last 64 changes, and says nothing about a cycle before them") {
    pin_history pin(false);
    for (std::uint64_t k = 1; k <= 64; ++k) pin.record(10 * k, k % 2 == 1);
    CHECK(pin.in(9) == std::optional<bool>(false)); // nothing lost yet
    CHECK(pin.in(10) == std::optional<bool>(true));
    for (std::uint64_t k = 0; k < 100; ++k) pin.record(641 + k, false); // no change: nothing is lost
    CHECK(pin.in(10) == std::optional<bool>(true));
    pin.record(800, true); // the 65th change
    CHECK(pin.in(19) == std::nullopt);
    CHECK(pin.in(20) == std::optional<bool>(false));
    CHECK(pin.in(800) == std::optional<bool>(true));
}

TEST_CASE("an answer is compared sample by sample as the edges are applied, and reported once, at "
          "its first sample that differs") {
    pin_history pin(false);
    answer_check c;
    c.add({told(10, false), told(20, true), told(30, true), told(40, false)});
    c.add({told(25, true)}); // a second answer, right
    CHECK(wrong(c, 12, pin).empty());
    CHECK(wrong(c, 13, pin).empty());
    pin.record(15, true);
    CHECK(wrong(c, 29, pin).empty());
    pin.record(30, false);                // told 1 at 30
    CHECK(wrong(c, 32, pin).empty());     // not yet used
    CHECK(wrong(c, 33, pin) == (bits{{30, true}}));
    pin.record(35, true); // 40 differs too: the answer is already reported
    CHECK(wrong(c, 50, pin).empty());
}

TEST_CASE("two answers that differ give two reports; a sample whose level is no longer kept counts as "
          "different") {
    pin_history pin(false);
    answer_check c;
    c.add({told(3, true)});
    c.add({told(4, true), told(5, true)});
    CHECK(wrong(c, 8, pin) == (bits{{3, true}, {4, true}}));
    c.add({told(10, false)});
    for (std::uint64_t k = 0; k < 65; ++k) pin.record(20 + k, k % 2 == 0);
    CHECK(wrong(c, 100, pin) == (bits{{10, false}}));
}

TEST_CASE("a bus master that was reset uses no sample from that edge on: those are never reported, the "
          "ones before it are") {
    pin_history pin(false);
    answer_check c;
    c.add({told(10, true), told(11, true)});
    c.forget_from(13); // 10 is used on edge 13, 11 on 14
    CHECK(wrong(c, 100, pin).empty());
    c.add({told(20, true), told(30, true)});
    c.add({told(21, false), told(40, true)});
    c.forget_from(24);
    CHECK(wrong(c, 100, pin) == (bits{{20, true}}));
    c.add({told(200, true)}); // the next command's answer counts again
    CHECK(wrong(c, 300, pin) == (bits{{200, true}}));
}

int main(int argc, char** argv) { return kalam::test::run_all(argc > 1 ? argv[1] : ""); }
