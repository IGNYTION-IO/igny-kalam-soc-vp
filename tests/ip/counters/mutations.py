#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-14
# Description : Mutation proofs for the counters block.
# =============================================================================
"""Mutation proofs for the counters block and its shared-layer additions (Kalam IP contract 3).

The driver is tests/ip/mutate.py: it copies the sources to scratch, applies one mutant at a time,
rebuilds and runs every IP test. The source tree is never modified.

Usage (managed interpreter, isolated mode):
  python3 -I tests/ip/counters/mutations.py --root <repository root> --scratch <empty dir> \
      --cmake <cmake 4.4.5> --make <make> --cxx <g++> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

V = "ip/common/src/view.cpp"
C = "ip/counters/src/counters_core.cpp"
CV = "ip/counters/src/counters_views.cpp"

STEP_TICK = "        if (source_ == cycle_source::every_clock || in.ctrl.retire) ++next_cycle.value;"
IDLE_TICK = "    if (source_ == cycle_source::every_clock || ctrl.retire) cycle_.value += n;"
STEP_HOLD = "        next_cycle.value = 0;\n        next_instret.value = 0;"
IDLE_HOLD = "        cycle_.value = 0;\n        instret_.value = 0;"

# name -> list of (file, old, new); `old` must occur exactly once in the file.
MUTANTS = {
    "lo-returns-post-increment-value (CNT-06)": [
        (C, "case ids::CYCLE_LO: return {regs::status::ok, low(cycle_.value), true, nullptr};",
         "case ids::CYCLE_LO: return {regs::status::ok, low(cycle_.value + 1), true, nullptr};")],
    "latch-post-increment-high-half (CNT-06, CNT-03)": [
        (C, "latch->high_latch = high(r->snapshot);", "latch->high_latch = high(r->snapshot + 1);")],
    "one-latch-for-both-counters (CNT-03)": [
        (C, ": r->id == ids::INSTRET_LO ? &next_instret", ": r->id == ids::INSTRET_LO ? &next_cycle")],
    "write-latches-high-half (section 3)": [
        (C, "    counter next_cycle = cycle_, next_instret = instret_;\n",
         "    counter next_cycle = cycle_, next_instret = instret_;\n"
         "    if (in.plan) next_cycle.high_latch = high(cycle_.value);\n")],
    "halted-clocks-not-counted (CNT-01, CORE-13)": [
        (C, STEP_TICK, "        if (in.ctrl.retire) ++next_cycle.value;"),
        (C, IDLE_TICK, "    if (ctrl.retire) cycle_.value += n;")],
    "instret-counts-every-clock (CNT-02, CORE-11)": [
        (C, "        if (in.ctrl.retire) ++next_instret.value;", "        ++next_instret.value;"),
        (C, "    if (ctrl.retire) instret_.value += n;", "    instret_.value += n;")],
    "boot-hold-does-not-clear-counters (CNT-05)": [
        (C, STEP_HOLD, "        (void)next_cycle;"),
        (C, IDLE_HOLD, "        (void)cycle_;")],
    "boot-hold-clears-latches-on-step (CNT-05)": [
        (C, STEP_HOLD, STEP_HOLD + "\n        next_cycle.high_latch = 0;\n        next_instret.high_latch = 0;")],
    "boot-hold-overwrites-instret-latch-on-step (CNT-05)": [
        (C, STEP_HOLD, "        next_instret.high_latch = high(next_instret.value);\n" + STEP_HOLD)],
    "boot-hold-clears-latches-on-idle (CNT-05)": [
        (C, IDLE_HOLD, IDLE_HOLD + "\n        cycle_.high_latch = 0;\n        instret_.high_latch = 0;")],
    "reset-keeps-latches (CNT-04, R8 d)": [
        (C, "        cycle_ = counter{};\n        instret_ = counter{};",
         "        cycle_.value = 0;\n        instret_.value = 0;")],
    "wrong-closed-form-advance (advance(n))": [
        (C, IDLE_TICK, "    if (source_ == cycle_source::every_clock || ctrl.retire) cycle_.value += n - 1;")],
    "ut-counts-every-step (UT-CYCLE-IS-INSTRET)": [
        (CV, ": core_holder(desc, cycle_source::retired_only),",
         ": core_holder(desc, cycle_source::every_clock),")],
    "ut-deviation-never-reported": [
        (CV, "    if (is_read && r.outcome == access_outcome::ok && counters_core.is_cycle_register(r.id))",
         "    if (false && is_read && r.outcome == access_outcome::ok && "
         "counters_core.is_cycle_register(r.id))")],
    "ut-deviation-on-any-read": [
        (CV, " && counters_core.is_cycle_register(r.id))", ")")],
    "access-hook-not-called (shared view)": [
        (V, "    observe_access(is_read, r);\n", "")],
    "ut-retirement-outside-run-accepted (A5)": [
        (V, "    if (!engine_.ready() || held_) {", "    if (false) {")],
    "ut-last-retirement-not-yet-counted (A5)": [
        (V, "    advance_steps(n + 1);", "    advance_steps(n);")],
    "ut-control-history-kept-forever (cost grows with run length)": [
        (V, "    if (applied > 0) ut_frame.forget_before(applied - 1);", "    (void)applied;")],
    "accept-high-half-latch-false (T8)": [
        (CV, "    if (high_half_latch.get_value()) return true;",
         "    if (true || high_half_latch.get_value()) return true;")],
    "counters-view-decodes-registers (C3 guard script)": [
        (CV, "    own_param(counters_params.high_half_latch);\n}\n\nvoid lt::validate_params",
         "    own_param(counters_params.high_half_latch);\n"
         "    (void)counters_core.registers().decode(regs::op::read, 0, 4, 0xF);\n}\n\n"
         "void lt::validate_params")],
    "counters-view-includes-generated-header (C3, refused by the build) [build]": [
        (CV, "#include <kalam/ip/counters/counters_views.hpp>\n",
         "#include <kalam/ip/counters/counters_views.hpp>\n#include <kalam/regs/generated/ids.hpp>\n")],
}


if __name__ == "__main__":
    mutate.main(MUTANTS)
