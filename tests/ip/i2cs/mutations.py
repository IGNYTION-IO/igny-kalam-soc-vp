#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-12-01
# Description : Mutation proofs for the I2C slave.
# =============================================================================
"""Mutation proof for the I2C slave: the section 9 table check, the bus logic (I2CS-01 to I2CS-09,
TOP-02, TOP-03), the master's drive (I2CM-07), the answer to the master and its check against the
pin, reset (RST-01), the closed form, the LT and UT views, the labels, the parameters (C5) and the
statistics (C9).

Usage: python3 -I -B mutations.py --root <repository root> --scratch <empty directory>
       --cmake <cmake> --make <make> --cxx <c++ compiler> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

C = "ip/i2cs/src/i2cs_core.cpp"
V = "ip/i2cs/src/i2cs_views.cpp"
H = "ip/i2cs/include/kalam/ip/i2cs/i2cs_core.hpp"
A = "ip/common/include/kalam/ip/answer_check.hpp"
E = "ip/common/src/engine.cpp"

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

    # ---- TOP-02, TOP-03: the lines and the edges (I2CS-09) --------------------------------------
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
    "start-keeps-sda (I2CS-09)": [
        (C, "        s.addressed = false;\n        s.sda_oe = false;\n    } else if (stop) {",
         "        s.addressed = false;\n    } else if (stop) {")],
    "stop-keeps-sda (I2CS-09)": [
        (C, "        s.addressed = false;\n        s.sda_oe = false;\n    } else if (rise) {",
         "        s.addressed = false;\n    } else if (rise) {")],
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
    "read-pointer-one-fall-early": [
        (C, "                s.sda_oe = false; // release SDA for the master's ACK or NACK\n",
         "                s.sda_oe = false; // release SDA for the master's ACK or NACK\n"
         "                s.pointer = (b.pointer + 1u) & 0x7u;\n"),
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
        (C, "q2 = q1 + q + wait,", "q2 = q1 + q + 0 * wait,")],
    "idle-bus-waits-in-bit-0 (I2CM-07)": [
        (C, "wait = b == 0 && t.scl_high ? 0 : t.q1_wait;", "wait = t.q1_wait;")],
    "idle-bus-never-waits (I2CM-07)": [
        (C, "wait = b == 0 && t.scl_high ? 0 : t.q1_wait;", "wait = t.scl_high ? 0 : t.q1_wait;")],
    "bit-0-never-waits (I2CM-07)": [
        (C, "wait = b == 0 && t.scl_high ? 0 : t.q1_wait;", "wait = b == 0 ? 0 : t.q1_wait;")],
    "ack-bit-not-released": [
        (C, "drive(q0, scl, b < 8 ? ((c.byte >> (7 - b)) & 1u) != 0 : true);",
         "drive(q0, scl, b < 8 ? ((c.byte >> (7 - b)) & 1u) != 0 : sda);")],
    "predict-skips-an-edge": [
        (C, "next < drives.size() ? drives[next].edge + 1 : last + 1;",
         "next < drives.size() ? drives[next].edge + 2 : last + 1;")],
    "predict-ignores-the-controls (RST-01)": [
        (C, "if (controls && controls->published(k - 1)) {", "if (false) {")],
    "predict-reads-the-next-cycle's-controls": [
        (C, "reset = !controls->at(k - 1).rst_n;", "reset = !controls->at(k).rst_n;")],
    "predict-reset-one-edge-late": [
        (C, "reset = !controls->at(k - 1).rst_n;", "reset = k > 1 && !controls->at(k - 2).rst_n;")],
    "predict-reset-keeps-the-flops (RST-01)": [
        (C, "            s = bus_state{};\n            s.address = reset_address_;\n            f = reset_file();\n",
         "            f = reset_file();\n")],
    "predict-reset-keeps-the-registers (RST-03)": [
        (C, "            f = reset_file();\n", "")],
    "predict-steps-over-a-control-change": [
        (C, "if (same_to != no_cycle) until =", "if (false && same_to != no_cycle) until =")],
    "predict-forgets-a-reset-in-force": [
        (C, "bool reset = controls && from > 0 &&", "bool reset = false && from > 0 &&")],
    "reset-edges-uncounted (contract 3)": [
        (H, "void hold_reset(std::uint64_t n) override { edge_ += n; }",
         "void hold_reset(std::uint64_t) override {}")],
    "engine-hides-reset-edges (contract 3)": [
        (E, "                core_.hold_reset(end - k);\n", "")],
    "engine-miscounts-reset-edges (contract 3)": [
        (E, "core_.hold_reset(end - k);", "core_.hold_reset(end - k + 1);")],

    # ---- the record of the pin, and the answers checked against it ------------------------------
    "sda-record-misses-reset (RST-01)": [
        (C, "        sda_low_.record(edge_, false);\n", "")],
    "sda-record-one-edge-late": [
        (C, "    sda_low_.record(edge_, bus_.sda_oe);", "    sda_low_.record(edge_ + 1, bus_.sda_oe);")],
    "pin-record-forgets-silently": [
        (A, "            forgotten_ = true;\n", "")],
    "pin-record-shorter": [
        (A, "if (changes_.size() > depth) {", "if (changes_.size() >= depth) {")],
    "pin-record-keeps-equal-levels": [
        (A, "        if (level == (changes_.empty() ? before_ : changes_.back().second)) return;\n", "")],
    "pin-read-one-cycle-late": [
        (A, "if (c->first <= cycle) return c->second;", "if (c->first < cycle) return c->second;")],
    "answer-checked-before-its-use": [
        (A, "            if (a[i].used <= applied) wrong(a[i]);", "            if (true) wrong(a[i]);")],
    "answer-checked-one-edge-late": [
        (A, "while (i < a.size() && a[i].used <= applied && pin", "while (i < a.size() && a[i].used < applied && pin"),
        (A, "            if (a[i].used <= applied) wrong(a[i]);", "            if (a[i].used < applied) wrong(a[i]);")],
    "answer-used-when-sampled (TOP-03)": [
        (V, "samples[i] + sync + 1, p.sda_oe[i]", "samples[i] + 0 * sync, p.sda_oe[i]")],
    "answer-used-one-edge-early (TOP-03)": [
        (V, "samples[i] + sync + 1, p.sda_oe[i]", "samples[i] + sync, p.sda_oe[i]")],

    # ---- the master's reset: both lines released at once (RST-01) -------------------------------
    "release-ignored (RST-01)": [
        (V, "    raise_lines(delay);\n    scl_ = sda_ = true;\n", "    (void)delay;\n")],
    "release-keeps-the-drive-of-the-command (RST-01)": [
        (V, "    raise_lines(delay);\n    scl_ = sda_ = true;\n", "    raise_lines(delay);\n")],
    "release-does-not-move-the-lines (RST-01)": [
        (V, "    raise_lines(delay);\n    scl_ = sda_ = true;\n", "    (void)delay;\n    scl_ = sda_ = true;\n")],
    "release-leaves-the-old-changes (RST-01)": [
        (V, "        engine_.drop_inputs(line, at.value()); // what was left of the command's drive\n", "")],
    "release-drops-without-raising (RST-01)": [
        (V, "        record_device_input(line, delay, 1u);\n", "")],
    "release-at-kernel-time (E6)": [
        (V, "        record_device_input(line, delay, 1u);\n",
         "        record_device_input(line, SC_ZERO_TIME, 1u);\n")],
    "release-keeps-the-answer (RST-01)": [
        (V, "    answers_.forget_from(edge + 1);\n", "")],
    "release-drops-the-sample-in-use (RST-01)": [
        (V, "    answers_.forget_from(edge + 1);\n", "    answers_.forget_from(edge);\n")],
    "release-keeps-the-next-sample (RST-01)": [
        (V, "    answers_.forget_from(edge + 1);\n", "    answers_.forget_from(edge + 2);\n")],
    "release-off-the-clock-accepted (CLK-01)": [
        (V, "    if (edge_time(edge) != at) {", "    if (false) {")],
    "ut-release-does-not-move-the-lines (RST-01)": [
        (V, "    record_device_input(in_port_scl, 1u, 0);\n"
            "    record_device_input(in_port_sda, 1u, i2cs_params.synchronizer_stages.get_value() + 1);\n",
         "")],
    "ut-release-one-step-short (TOP-03)": [
        (V, "i2cs_params.synchronizer_stages.get_value() + 1);", "i2cs_params.synchronizer_stages.get_value());")],
    "drop-keeps-that-time": [
        (E, "return e.first >= time;", "return e.first > time;")],
    "drop-forgets-everything": [
        (E, "return e.first >= time;", "return e.first >= 0 * time;")],
    "drop-forgets-one-change": [
        (E, "    h.erase(std::find_if(h.begin(), h.end(), [time](const auto& e) { return e.first >= time; }),\n            h.end());",
         "    const auto at = std::find_if(h.begin(), h.end(), [time](const auto& e) { return e.first >= time; });\n    if (at != h.end()) h.erase(at);")],
    "drop-accepts-any-port": [
        (E, "void engine::drop_inputs(std::uint32_t port, std::uint64_t time) {\n"
            "    if (port >= inputs_.size()) throw std::out_of_range(\"input port\");",
         "void engine::drop_inputs(std::uint32_t port, std::uint64_t time) {\n"
         "    if (port >= inputs_.size()) return;")],
    "forget-keeps-the-edge-itself": [
        (A, "a.back().used >= edge) a.pop_back();", "a.back().used > edge) a.pop_back();")],
    "forget-drops-everything": [
        (A, "a.back().used >= edge) a.pop_back();", "a.back().used >= 0 * edge) a.pop_back();")],
    "forget-drops-one-sample": [
        (A, "            while (!a.empty() && a.back().used >= edge) a.pop_back();",
         "            if (!a.empty() && a.back().used >= edge) a.pop_back();")],
    "answer-reported-again": [
        (A, "            else open.emplace_back(", "            if (i + 1 < a.size()) open.emplace_back(")],
    "answer-dropped-after-a-check": [
        (A, "        open_ = std::move(open);", "        open_.clear();")],

    # ---- the views ------------------------------------------------------------------------------
    "ack-always": [
        (V, "r.ack = oe.size() == 1 && oe[0];", "r.ack = true;")],
    "read-bit-order": [
        (V, "if (!oe[b]) r.data = std::uint8_t(r.data | (0x80u >> b));",
         "if (!oe[b]) r.data = std::uint8_t(r.data | (1u << b));")],
    "timing-wait-not-passed (I2CM-07)": [
        (V, "{t.quarter, t.q1_wait, t.sync, t.scl_high}", "{t.quarter, 0, t.sync, t.scl_high}")],
    "timing-idle-bus-not-passed (I2CM-07)": [
        (V, "{t.quarter, t.q1_wait, t.sync, t.scl_high}", "{t.quarter, t.q1_wait, t.sync, false}")],
    "lt-controls-not-passed (RST-01)": [
        (V, "s.drives, s.samples, controls());", "s.drives, s.samples);")],
    "lt-drive-one-edge-late": [
        (V, "const sc_time delay = edge_time(d.edge) - sc_time_stamp();",
         "const sc_time delay = edge_time(d.edge + 1) - sc_time_stamp();")],
    "lt-clock-unchecked": [
        (V, "if (t.clock != period() || t.quarter == 0) {", "if (t.quarter == 0) {")],
    "lt-edge-unchecked": [
        (V, "    if (edge_time(first) != at) {", "    if (false) {")],
    "pull-ups-missing (TOP-02)": [
        (V, "    engine_.record_input(in_port_scl, 0, 1);\n    engine_.record_input(in_port_sda, 0, 1);\n"
            "    deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid lt::",
         "    deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid lt::")],
    "answer-label-missing": [
        (V, "    deviation(\"LT-I2C-SLAVE-ANSWER-AT-START\",",
         "    if (false) deviation(\"LT-I2C-SLAVE-ANSWER-AT-START\",")],
    "late-load-not-declared": [
        (V, "    if (c.op == bus_op::read && !p.loads.empty())", "    if (c.op == bus_op::stop)")],
    "late-load-declared-for-a-byte-in-hand": [
        (V, "    if (c.op == bus_op::read && !p.loads.empty())", "    if (c.op == bus_op::read)")],
    "late-load-declared-for-a-write": [
        (V, "    if (c.op == bus_op::read && !p.loads.empty())", "    if (c.op != bus_op::stop && !p.loads.empty())")],
    "ack-not-checked": [
        (V, "    answers_.add(bits);", "    if (c.op == bus_op::read) answers_.add(bits);")],
    "byte-not-checked": [
        (V, "    answers_.add(bits);", "    if (c.op == bus_op::write) answers_.add(bits);")],
    "mismatch-is-a-contract-error": [
        (V, "fault_kind::model_fault, \"answer-mismatch\",",
         "fault_kind::initiator_contract, \"answer-mismatch\",")],
    "read-pointer-label-missing": [
        (V, "    deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid lt::",
         "    if (false) deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid lt::")],
    "ut-read-pointer-label-missing": [
        (V, "    deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid ut::",
         "    if (false) deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid ut::")],
    "read-pointer-label-only-with-a-command": [
        (V, "    deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid lt::", "}\n\nvoid lt::"),
        (V, "    deviation(\"LT-I2C-SLAVE-ANSWER-AT-START\",",
         "    deviation(read_pointer_id, read_pointer_text);\n"
         "    deviation(\"LT-I2C-SLAVE-ANSWER-AT-START\",")],
    "provisional-label-for-every-edge": [
        (V, "    deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid lt::",
         "    deviation(\"PROVISIONAL-I2C-SLAVE-EDGES\", \"provisional\");\n}\n\nvoid lt::")],
    "ut-provisional-label-for-every-edge": [
        (V, "    deviation(read_pointer_id, read_pointer_text);\n}\n\nvoid ut::",
         "    deviation(\"PROVISIONAL-I2C-SLAVE-EDGES\", \"provisional\");\n}\n\nvoid ut::")],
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
        (V, "        ++mismatches_; // one report for the command\n", "")],
    "settle-skips-the-checks": [
        ("ip/common/src/view.cpp", "    engine_.advance_to(cycle_of(t));\n    after_settle();\n",
         "    engine_.advance_to(cycle_of(t));\n")],
    "lt-settle-not-checked": [
        (V, "void lt::after_settle() { check_answers(); }", "void lt::after_settle() {}")],
    "lt-access-not-checked": [
        (V, "    lt_view_base::after_access();\n    check_answers();\n", "    lt_view_base::after_access();\n")],
}

if __name__ == "__main__":
    mutate.main(MUTANTS)
