#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-12-01
# Description : Mutation proofs for the I2C slave.
# =============================================================================
"""Mutation proof for the I2C slave: the section 9 table check, the bus logic (I2CS-01 to I2CS-08,
TOP-02, TOP-03, on the provisional edges), the master's drive (I2CM-07), the
answer to the master, reset (RST-01), the closed form, the LT and UT views, the labels, the
parameters (C5) and the statistics (C9).

Usage: python3 -I -B mutations.py --root <repository root> --scratch <empty directory>
       --cmake <cmake> --make <make> --cxx <c++ compiler> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

C = "ip/i2cs/src/i2cs_core.cpp"
V = "ip/i2cs/src/i2cs_views.cpp"

MUTANTS = {
    # ---- the section 9 table ------------------------------------------------------------------
    "bank-kind-unchecked": [
        (C, "if (std::strcmp(desc.ip, \"i2c_slave\") != 0) throw",
         "if (std::strcmp(desc.ip, \"i2c_slave\") != 0 && false) throw")],
    "reg-effect-unchecked": [
        (C, "!is(r[i], 4 * i, access::rw, write_effect::assign_external_master_wins_same_cycle) ||",
         "false ||")],
    "addr-mask-unchecked": [
        (C, "r[ids::ADDR].writable_mask != ids::ADDR_ADDRESS_MASK ||", "false ||")],
    "status-w1c-unchecked": [
        (C, "r[ids::STATUS].w1c_mask != ids::STATUS_MASTER_WROTE_MASK ||", "false ||")],
    "status-computed-unchecked": [
        (C, "r[ids::STATUS].computed_mask != ids::STATUS_ADDRESSED_MASK)", "false)")],

    # ---- TOP-02, TOP-03: the lines and the edges (provisional) ---------------------------------
    "events-one-flop-early (TOP-03)": [
        (C, "const bool rise = !b.scl3 && b.scl2;", "const bool rise = !b.scl2 && b.scl1;"),
        (C, "const bool fall = b.scl3 && !b.scl2;", "const bool fall = b.scl2 && !b.scl1;")],
    "start-not-detected": [
        (C, "const bool start = b.scl2 && b.scl3 && b.sda3 && !b.sda2;", "const bool start = false;")],
    "stop-not-detected": [
        (C, "const bool stop = b.scl2 && b.scl3 && !b.sda3 && b.sda2;", "const bool stop = false;")],
    "own-drive-unseen (TOP-02)": [
        (C, "s.sda1 = sda && !b.sda_oe;", "s.sda1 = sda;")],
    "settle-ignores-sda (contract 3)": [
        (C, "        if (bus_.settled(scl, sda && !bus_.sda_oe)) break;",
         "        if (bus_.scl1 == scl && bus_.scl2 == scl && bus_.scl3 == scl) break;")],
    "idle-edges-uncounted (contract 3)": [
        (C, "    edge_ += n;\n}", "}")],

    # ---- I2CS-01, I2CS-06: address ------------------------------------------------------------
    "any-address-acked (I2CS-01)": [
        (C, "if ((b.shift >> 1) == b.address) {", "if ((b.shift >> 1) == b.address || true) {")],
    "address-live (I2CS-06)": [
        (C, "if ((b.shift >> 1) == b.address) {", "if ((b.shift >> 1) == regs.addr) {")],
    "address-not-latched-at-start (I2CS-06)": [
        (C, "        s.address = regs.addr;\n", "")],
    "start-keeps-addressed": [
        (C, "        ev.start = true;", "        ev.start = true;\n        const bool keep = b.addressed;"),
        (C, "        s.address = regs.addr;\n        s.addressed = false;",
         "        s.address = regs.addr;\n        s.addressed = keep;")],
    "stop-keeps-addressed": [
        (C, "        s.st = phase::idle;\n        s.addressed = false;", "        s.st = phase::idle;")],
    "no-ack-for-address (I2CS-01)": [
        (C, "                    s.read = (b.shift & 1u) != 0;\n                    s.st = phase::ack_out;\n"
            "                    s.sda_oe = true;",
         "                    s.read = (b.shift & 1u) != 0;\n                    s.st = phase::ack_out;\n"
            "                    s.sda_oe = false;")],
    "addressed-not-reported": [
        (C, "bus_.addressed ? ids::STATUS_ADDRESSED_MASK : 0u", "0u")],

    # ---- I2CS-04, I2CS-05, I2CS-07, I2CS-08: the bytes written --------------------------------
    "pointer-two-bits (I2CS-05)": [
        (C, "s.pointer = b.shift & 0x7u;", "s.pointer = b.shift & 0x3u;")],
    "pointer-no-wrap": [
        (C, "s.pointer = (b.pointer + 1u) & 0x7u; // wraps 7 -> 0",
         "s.pointer = b.pointer < 7u ? std::uint8_t(b.pointer + 1u) : b.pointer;")],
    "data-to-pointer-byte (I2CS-05)": [
        (C, "            if (b.acked == 1) {\n                ev.pointer = true;",
         "            if (b.acked == 9) {\n                ev.pointer = true;")],
    "discard-counts-condition-rise (I2CS-07)": [
        (C, "ev.discarded = b.st == phase::receive && b.bits > 1;\n        s.st = phase::receive;",
         "ev.discarded = b.st == phase::receive && b.bits > 0;\n        s.st = phase::receive;")],
    "core-write-wins (I2CS-04)": [
        (C, "        bank_.apply_hw(regs::reg_id(ev.wrote_index), ev.wrote_byte, 0xFFu);\n",
         "        bank_.apply_hw(regs::reg_id(ev.wrote_index), ev.wrote_byte, 0xFFu);\n"
         "        if (p && core_reg == int(ev.wrote_index)) bank_.apply(*p);\n")],
    "clear-wins (I2CS-08)": [
        (C, "        bank_.apply_hw(ids::STATUS, ids::STATUS_MASTER_WROTE_MASK, ids::STATUS_MASTER_WROTE_MASK);\n",
         "        bank_.apply_hw(ids::STATUS, ids::STATUS_MASTER_WROTE_MASK, ids::STATUS_MASTER_WROTE_MASK);\n"
         "        if (core_clear) bank_.apply_hw(ids::STATUS, 0, ids::STATUS_MASTER_WROTE_MASK);\n")],
    "master-wrote-not-set": [
        (C, "        bank_.apply_hw(ids::STATUS, ids::STATUS_MASTER_WROTE_MASK, ids::STATUS_MASTER_WROTE_MASK);\n",
         "")],

    # ---- the bytes sent --------------------------------------------------------------------------
    "capture-before-core-write": [
        (C, "    int core_reg = -1;", "    reg_file f = file();\n    int core_reg = -1;"),
        (C, "    // 2. One bus event.\n    reg_file f = file();\n", "    // 2. One bus event.\n")],
    "send-bit-order": [
        (C, "s.sda_oe = (b.shift & 0x40u) == 0;", "s.sda_oe = (b.shift & 0x80u) == 0;")],
    "read-pointer-not-advancing (I2CS-05)": [
        (C, "            s.pointer = (b.pointer + 1u) & 0x7u;\n            if (!b.read) {",
         "            if (!b.read) {")],
    "read-ignores-nack": [
        (C, "            if (!b.read) {", "            if (true) {")],

    # ---- reset, the master's drive, the prediction --------------------------------------------
    "flops-not-reset (RST-01)": [
        (C, "        bus_ = bus_state{};\n", "")],
    "sample-lag-one-short (I2CM-07)": [
        (C, "const std::uint64_t lag = std::uint64_t(t.sync) + 1;",
         "const std::uint64_t lag = std::uint64_t(t.sync);")],
    "q1-wait-dropped (I2CM-07)": [
        (C, "q2 = q1 + q + w,", "q2 = q1 + q,")],
    "ack-bit-not-released": [
        (C, "drive(q0, scl, b < 8 ? ((c.byte >> (7 - b)) & 1u) != 0 : true);",
         "drive(q0, scl, b < 8 ? ((c.byte >> (7 - b)) & 1u) != 0 : sda);")],
    "predict-skips-an-edge": [
        (C, "next < drives.size() ? drives[next].edge + 1 : last + 1;",
         "next < drives.size() ? drives[next].edge + 2 : last + 1;")],

    # ---- the views ------------------------------------------------------------------------------
    "ack-always": [
        (V, "r.ack = oe.size() == 1 && oe[0];", "r.ack = true;")],
    "read-bit-order": [
        (V, "if (!oe[b]) r.data = std::uint8_t(r.data | (0x80u >> b));",
         "if (!oe[b]) r.data = std::uint8_t(r.data | (1u << b));")],
    "timing-wait-not-passed (I2CM-07)": [
        (V, "master_schedule(c, {t.quarter, t.q1_wait, t.sync}, first, scl_, sda_);",
         "master_schedule(c, {t.quarter, 0, t.sync}, first, scl_, sda_);")],
    "lt-drive-one-edge-late": [
        (V, "const sc_time delay = edge_time(d.edge) - sc_time_stamp();",
         "const sc_time delay = edge_time(d.edge + 1) - sc_time_stamp();")],
    "lt-clock-unchecked": [
        (V, "if (t.clock != period() || t.quarter == 0) {", "if (t.quarter == 0) {")],
    "lt-edge-unchecked": [
        (V, "    if (edge_time(first) != at) {", "    if (false) {")],
    "pull-ups-missing (TOP-02)": [
        (V, "    engine_.record_input(in_port_scl, 0, 1);\n    engine_.record_input(in_port_sda, 0, 1);\n"
            "    deviation(provisional_id, provisional_text);\n}\n\nvoid lt::",
         "    deviation(provisional_id, provisional_text);\n}\n\nvoid lt::")],
    "late-load-not-declared": [
        (V, "    if (c.op == bus_op::read) predicted(p, from);\n", "")],
    "mismatch-not-reported": [
        (V, "        if (!same) {", "        if (!same && false) {")],
    "lt-provisional-label-missing": [
        (V, "    deviation(provisional_id, provisional_text);\n}\n\nvoid lt::",
         "}\n\nvoid lt::")],
    "ut-provisional-label-missing": [
        (V, "    deviation(provisional_id, provisional_text);\n}\n\nvoid ut::",
         "}\n\nvoid ut::")],
    "ut-deviation-missing": [
        (V, "    deviation(\"UT-I2C-SLAVE-IN-CALL\",", "    if (false) deviation(\"UT-I2C-SLAVE-IN-CALL\",")],
    "ut-command-not-run-to-end": [
        (V, "    if (s.end > step()) record_device_input(in_port_scl, scl ? 1u : 0u, unsigned(s.end - step()));\n",
         "")],

    # ---- parameters (C5) and statistics (C9) --------------------------------------------------
    "address-reset-accepted (C5)": [
        (V, "if (address_reset.get_value() != generated_address_reset_)",
         "if (address_reset.get_value() != generated_address_reset_ && false)")],
    "external-write-loses-accepted (C5)": [
        (V, "if (!external_write_wins.get_value())", "if (!external_write_wins.get_value() && false)")],
    "clock-stretch-accepted (C5)": [
        (V, "if (clock_stretch.get_value())", "if (clock_stretch.get_value() && false)")],
    "sync-stages-accepted (C5)": [
        (V, "if (synchronizer_stages.get_value() != 2)", "if (synchronizer_stages.get_value() != 2 && false)")],
    "stats-swapped (C9)": [
        (V, "<< \",\\\"bytes_written\\\":\" << c.bytes_written", "<< \",\\\"bytes_written\\\":\" << c.bytes_sent")],
    "mismatches-not-counted (C9)": [
        (V, "            ++mismatches_;\n", "")],
    "settle-skips-the-checks": [
        ("ip/common/src/view.cpp", "    engine_.advance_to(cycle_of(t));\n    after_settle();\n",
         "    engine_.advance_to(cycle_of(t));\n")],
    "lt-settle-not-checked": [
        (V, "void lt::after_settle() { check_loads(); }", "void lt::after_settle() {}")],
    "lt-access-not-checked": [
        (V, "    lt_view_base::after_access();\n    check_loads();\n", "    lt_view_base::after_access();\n")],
}

if __name__ == "__main__":
    mutate.main(MUTANTS)
