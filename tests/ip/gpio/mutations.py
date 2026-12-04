#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-14
# Description : Mutation proofs for the GPIO block and the shared engine.
# =============================================================================
"""Mutation proofs for the GPIO block and the shared IP engine (Kalam IP contract 3).

The driver is tests/ip/mutate.py: it copies the sources to scratch, applies one mutant at a time,
rebuilds and runs every IP test. The source tree is never modified.

Usage (managed interpreter, isolated mode):
  python3 -I tests/ip/gpio/mutations.py --root <repository root> --scratch <empty dir> \
      --cmake <cmake 4.4.5> --make <make> --cxx <g++> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

E = "ip/common/src/engine.cpp"
V = "ip/common/src/view.cpp"
C = "ip/gpio/src/gpio_core.cpp"
GV = "ip/gpio/src/gpio_views.cpp"

# name -> list of (file, old, new); `old` must occur exactly once in the file.
MUTANTS = {
    "sample-current-input-value (Trace B)": [
        (E, "        if (e.first >= t) break;\n        v = e.second;",
         "        if (e.first > t) break;\n        v = e.second;")],
    "keep-plan-across-reset-epoch (Trace G)": [
        (E, "                ++stats_.reset_cancels;\n",
         "                ++stats_.reset_cancels;\n                pending_ = due;\n"
         "                pending_->edge = k + 1;\n                pending_->epoch = epoch_ + 1;\n")],
    "diagnose-first-reset-cycle-as-contract (Trace G)": [
        (E, "if (prev.rst_n && !now.rst_n) return admission::first_reset_cycle;",
         "if (prev.rst_n && !now.rst_n) return admission::refused_reset;")],
    "admit-access-during-reset (Trace H)": [
        (E, "if (!prev.rst_n && !now.rst_n) return admission::refused_reset;",
         "if (false && !prev.rst_n && !now.rst_n) return admission::refused_reset;")],
    "admit-access-during-boot-hold (Trace H hold)": [
        (E, "if (prev.boot_hold && now.boot_hold) return admission::refused_hold;",
         "if (false && prev.boot_hold && now.boot_hold) return admission::refused_hold;")],
    "accept-access-before-reset (R8 a)": [
        (E, "if (!reset_seen_ || c == 0) return admission::refused_unready;",
         "if (c == 0) return admission::refused_unready;")],
    "apply-stale-epoch-operation (R8' i, k)": [
        (E, "} else if (due->epoch != epoch_) {", "} else if (false && due->epoch != epoch_) {")],
    "ignore-control-mismatch (R8' j)": [
        (E, "            if (!frame_ok) {", "            if (false && !frame_ok) {")],
    "reset-from-unsynchronised-control (Trace G)": [
        (E, "        const ctrl_state ctrl = frame_.at(k - 1);",
         "        const ctrl_state ctrl = frame_.at(k);")],
    "batch-across-input-changes (advance(n))": [
        (E, "if (in_change != no_cycle) end", "if (false && in_change != no_cycle) end")],
    "no-control-boundary-deadline (reset, no later access)": [
        (E, "    take(next_control_edge());\n", "")],
    "allow-second-access-in-cycle (T4)": [
        (E, "if (last_access_cycle_ && *last_access_cycle_ == c)",
         "if (false && last_access_cycle_ && *last_access_cycle_ == c)")],
    "hole-is-not-success (MAP-06)": [
        (E, "        r.outcome = access_outcome::hole;",
         "        r.outcome = access_outcome::undefined_subword;")],
    "debug-read-of-wo-transfers (debug)": [
        (E, "    const auto& bank = core_.registers();\n"
            "    if (bank.describe().registers[id].mode == regs::access::wo)\n"
            "        return {regs::status::contract, 0, false, nullptr}; // nothing to show (C1.6)\n",
         "")],
    "stamp-record-at-emission-time (Trace F, O4 mutant 3)": [
        (V, "    delay = at - now;\n    return true;", "    delay = SC_ZERO_TIME;\n    return true;")],
    "notify-without-cancel-and-rearm (drain, O4 mutant 2)": [
        (V, "    wake_.cancel();\n    const auto d = engine_.next_deadline();",
         "    const auto d = engine_.next_deadline();"),
        (V, "void lt_view_base::on_wake() { settle(sc_time_stamp()); }",
         "void lt_view_base::on_wake() { engine_.advance_to(cycle_of(sc_time_stamp())); }")],
    "access-cycle-ignores-annotated-delay (LT timing)": [
        (V, "    return cycle_of(sc_time_stamp() + delay);",
         "    (void)delay;\n    return cycle_of(sc_time_stamp());")],
    "deviation-reported-every-time (once per ID)": [
        (V, "    if (!fired_.insert(id).second) return;\n", "    fired_.insert(id);\n")],
    "one-synchroniser-stage (GPIO-01, GPIO-02)": [
        (C, "return {regs::status::ok, sync2_, true, nullptr};",
         "return {regs::status::ok, sync1_, true, nullptr};")],
    "reset-keeps-synchroniser (R8 e, GPIO-02)": [
        (C, "        sync1_ = sync2_ = 0;\n", "")],
    "wrong-closed-form-advance (advance(n))": [
        (C, "        sync2_ = raw;\n        sync1_ = raw;", "        sync2_ = sync1_;\n        sync1_ = raw;")],
    "ro-write-has-effect (section 3)": [
        (C, "            break; // RO IN: the write is ignored",
         "            bank_.apply_hw(ids::OUT, bits, mask_);\n            break; // RO IN")],
    "toggle-uses-set (OUT_TGL)": [
        (C, "bank_.apply_hw(ids::OUT, out ^ bits, mask_);", "bank_.apply_hw(ids::OUT, out | bits, mask_);")],
    "no-pre-reset-outputs (contract R2)": [
        (C, "    sink.emit(out_port_gpio_o, last_out_);\n    sink.emit(out_port_gpio_oe, last_oe_);",
         "    (void)sink;")],
    "accept-any-gpio-width (T8)": [
        (GV, "    if (gpio_width.get_value() != width) {", "    if (false && gpio_width.get_value() != width) {")],
    "reset-overrides-applied-hold (K2 first-match order)": [
        (E, "    if (prev.boot_hold && now.boot_hold) return admission::refused_hold;\n"
            "    if (prev.rst_n && !now.rst_n) return admission::first_reset_cycle;\n",
         "    if (prev.rst_n && !now.rst_n) return admission::first_reset_cycle;\n"
         "    if (prev.boot_hold && now.boot_hold) return admission::refused_hold;\n")],
    "parameters-not-locked (C5.5)": [
        (V, "    for (auto* p : params_) p->lock(this);\n", "")],
    "parameters-locked-without-owner-password (C5.5)": [
        (V, "p->lock(this);", "p->lock();")],
    "no-validation-at-end-of-elaboration (C5.5)": [
        (V, "    validate_params(why);\n", "")],
    "stats-ignore-identity (C6.5)": [
        (V, "    json_string(o, identity_.config_field());",
         "    json_string(o, std::string(\"spec-default\"));")],
    "variant-reported-as-default (C6.5)": [
        (V, "return variant ? \"variant \" + config_sha256.substr(0, 8) : \"spec-default\";",
         "return \"spec-default\";")],
    "malformed-identity-accepted (A7)": [
        (V, "    if (!identity_.well_formed())\n", "    if (false && !identity_.well_formed())\n")],
    "unidentified-reported-as-default (C6.5)": [
        (V, "if (!well_formed()) return \"unidentified\";", "if (!well_formed()) return \"spec-default\";")],
    "debug-read-counted (C1.6)": [
        (E, "    r.transferred = true; // debug reads never change statistics (C1.6)",
         "    ++stats_.reads;\n    r.transferred = true;")],
    "view-decodes-registers (C3 guard script)": [
        (GV, "    record_device_input(in_port_gpio_i, delay, value);\n",
         "    record_device_input(in_port_gpio_i, delay, value);\n"
         "    (void)gpio_core.registers().decode(regs::op::read, 0, 4, 0xF);\n")],
    "view-includes-generated-header (C3, refused by the build) [build]": [
        (GV, "#include <bitset>\n", "#include <bitset>\n#include <kalam/regs/generated/ids.hpp>\n")],
}


if __name__ == "__main__":
    mutate.main(MUTANTS)
