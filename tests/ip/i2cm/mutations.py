#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-27
# Description : Mutation proofs for the I2C master and the I2C register test device.
# =============================================================================
"""Mutation proof for the I2C master: the section 9 table check, I2CM-01 to I2CM-08 (the commands
after a NACK, ACK_ERR loaded by each WRITE, the start of quarter 2 with and without a held SCL, the
STATUS edges), reset (RST-01, RST-02, R4), the closed form, the bus port's wired-AND and
timing (E6), the labels, the parameters (C5), the statistics (C9) and the I2C register test
device.

Usage: python3 -I -B mutations.py --root <repository root> --scratch <empty directory>
       --cmake <cmake> --make <make> --cxx <c++ compiler> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

C = "ip/i2cm/src/i2cm_core.cpp"
V = "ip/i2cm/src/i2cm_views.cpp"
R = "devices/i2c_regs/include/kalam/devices/i2c_regs.hpp"

MUTANTS = {
    # ---- the section 9 table ------------------------------------------------------------------
    "bank-kind-unchecked": [
        (C, "if (std::strcmp(desc.ip, \"i2c_master\") != 0) throw",
         "if (std::strcmp(desc.ip, \"i2c_master\") != 0 && false) throw")],
    "presc-mask-unchecked": [
        (C, "r[ids::PRESC].writable_mask != ids::PRESC_PRESCALER_MASK ||", "false ||")],
    "cmd-effect-unchecked": [
        (C, "!is(r[ids::CMD], 0x08, access::wo,\n"
            "            write_effect::execute_legal_command_if_enabled_and_not_busy_otherwise_ignore) ||",
         "false ||")],
    "ack-err-storage-unchecked": [
        (C, "r[ids::STATUS].stored_mask != ids::STATUS_ACK_ERR_MASK ||", "false ||")],

    # ---- I2CM-01, I2CM-05: command decode -----------------------------------------------------
    "nack-bit-masked (I2CM-05)": [
        (C, "switch (cmd & 0x1Fu) {", "switch (cmd & 0x0Fu) {")],
    "reserved-bits-decoded (I2CM-05)": [
        (C, "switch (cmd & 0x1Fu) {", "switch (cmd) {")],
    "enable-unchecked (I2CM-05)": [
        (C, "if (!(ctrl_before & ids::CTRL_EN_MASK)) {",
         "if (!(ctrl_before & ids::CTRL_EN_MASK) && false) {")],
    "read-nack-lost (I2CM-01)": [
        (C, "case ids::CMD_READ_MASK | ids::CMD_NACK_MASK: nack = true;",
         "case ids::CMD_READ_MASK | ids::CMD_NACK_MASK: nack = false;")],
    "write-sends-no-byte (I2CM-06)": [
        (C, "c.data = std::uint8_t(reg(ids::TXDATA) & ids::TXDATA_DATA_MASK);", "c.data = 0;")],

    # ---- I2CM-04, I2CM-07: BUSY and duration --------------------------------------------------
    "period-without-plus-one (I2CM-07)": [
        (C, "return bits * 4u * (presc + 1u) +", "return bits * 4u * (presc ? presc : 1u) +")],
    "quarter-2-on-the-quarter-alone (I2CM-07)": [
        (C, "return seen > quarter ? seen - quarter : 0u;", "return 0u * seen * quarter;")],
    "quarter-2-on-the-second-edge (I2CM-07)": [
        (C, "held + sync_clocks + 1u,", "held + sync_clocks,")],
    "quarter-2-on-the-fourth-edge (I2CM-07)": [
        (C, "held + sync_clocks + 1u,", "held + sync_clocks + 2u,")],
    "quarter-2-after-both (I2CM-07)": [
        (C, "return seen > quarter ? seen - quarter : 0u;", "return held ? seen - 1u : seen > quarter ? seen - quarter : 0u;")],
    "wait-once-per-command (I2CM-07)": [
        (C, "waits = scl_high ? bits - 1u : bits;", "waits = scl_high ? 0u : 1u;")],
    "idle-bus-waits-in-bit-0 (I2CM-07)": [
        (C, "waits = scl_high ? bits - 1u : bits;", "waits = scl_high ? bits : bits;")],
    "idle-bus-never-waits (I2CM-07)": [
        (C, "waits = scl_high ? bits - 1u : bits;", "waits = scl_high ? 0u : bits;")],
    "stop-leaves-scl-low (I2CM-07)": [
        (C, "scl_high_ = c.op == operation::stop;", "scl_high_ = false;")],
    "start-leaves-scl-high (I2CM-07)": [
        (C, "scl_high_ = c.op == operation::stop;",
         "scl_high_ = c.op == operation::stop || c.op == operation::start;")],
    "byte-leaves-scl-high (I2CM-03)": [
        (C, "scl_high_ = c.op == operation::stop;", "scl_high_ = c.op != operation::start;")],
    "reset-leaves-scl-low (RST-01)": [
        (C, "        scl_high_ = true; // the reset releases both lines and sets the synchronisers to 1\n", "")],
    "byte-eight-periods (I2CM-07)": [
        (C, "? 9u : 1u;", "? 8u : 1u;")],
    "busy-not-reported (I2CM-04)": [
        (C, "(busy_ ? ids::STATUS_BUSY_MASK : 0u)", "(0u)")],
    "bus-active-not-reported": [
        (C, "(bus_active_ ? ids::STATUS_BUS_ACTIVE_MASK : 0u)", "(0u)")],
    "duration-one-short (I2CM-07)": [
        (C, "completes = --remaining_ == 0;", "completes = --remaining_ <= 1;")],
    "closed-form-one-short (contract 3)": [
        (C, "    if (n >= remaining_) {", "    if (n + 1 >= remaining_) {")],
    "closed-form-skips-stretch (contract 3)": [
        (C, "    if (stretch_pending_) add_stretch(inputs[in_port_reply]);",
         "    stretch_pending_ = false;")],

    # ---- I2CM-02: clock stretching ------------------------------------------------------------
    "stretch-ignored (I2CM-02)": [
        (C, "    remaining_ += s;\n", "")],

    "start-and-stop-not-stretched (I2CM-02)": [
        (C, "    stretch_pending_ = true; // I2CM-02",
         "    stretch_pending_ = c.op == operation::write || c.op == operation::read; // I2CM-02")],

    # ---- I2CM-03: ACK_ERR and the commands after a NACK ---------------------------------------
    "nack-not-flagged (I2CM-03)": [
        (C, "const bool nacked = !reply::unpack(reply_input).ack;",
         "const bool nacked = !reply::unpack(reply_input).ack && false;")],
    "ack-err-sticky (I2CM-03)": [
        (C, "bank_.apply_hw(ids::STATUS, nacked ? ids::STATUS_ACK_ERR_MASK : 0u, ids::STATUS_ACK_ERR_MASK);",
         "if (nacked) bank_.apply_hw(ids::STATUS, ids::STATUS_ACK_ERR_MASK, ids::STATUS_ACK_ERR_MASK);")],
    "read-clears-ack-err (I2CM-03)": [
        (C, "        bank_.apply_hw(ids::RXDATA, r.data, ids::RXDATA_DATA_MASK); // the last byte received\n",
         "        bank_.apply_hw(ids::RXDATA, r.data, ids::RXDATA_DATA_MASK); // the last byte received\n"
         "        bank_.apply_hw(ids::STATUS, 0, ids::STATUS_ACK_ERR_MASK);\n")],
    "start-keeps-ack-err (I2CM-03)": [
        (C, "bank_.apply_hw(ids::STATUS, 0, ids::STATUS_ACK_ERR_MASK);", "(void)0;")],

    # ---- the STATUS phase (I2CM-08) -------------------------------------------------------------
    "start-phase-at-completion (I2CM-08)": [
        (C, "        bank_.apply_hw(ids::STATUS, 0, ids::STATUS_ACK_ERR_MASK); // ACK_ERR: cleared by START\n"
            "        bus_active_ = true;\n",
         ""),
        (C, "    case operation::start: break;",
         "    case operation::start:\n"
         "        bank_.apply_hw(ids::STATUS, 0, ids::STATUS_ACK_ERR_MASK);\n"
         "        bus_active_ = true;\n"
         "        break;")],
    "bus-active-at-completion (I2CM-08)": [
        (C, "        bus_active_ = true;\n        break;", "        break;"),
        (C, "    case operation::start: break;", "    case operation::start: bus_active_ = true; break;")],
    "ack-sampled-at-completion (I2CM-08)": [
        (C, "if (ack_pending_ && remaining_ == ack_lead_)", "if (ack_pending_ && remaining_ == 0)"),
        (C, "if (ack_pending_ && n >= remaining_ - ack_lead_)", "if (ack_pending_ && n >= remaining_)")],
    "ack-lead-one-quarter (I2CM-08)": [
        (C, "ack_lead_ = 2u * quarter;", "ack_lead_ = quarter;")],
    "ack-lead-fixed-clocks (I2CM-08)": [
        (C, "ack_lead_ = 2u * quarter;", "ack_lead_ = 2u + 0u * quarter;")],
    "closed-form-ack-late (contract 3)": [
        (C, "if (ack_pending_ && n >= remaining_ - ack_lead_)", "if (ack_pending_ && n > remaining_ - ack_lead_)")],
    "ack-lead-without-plus-one (I2CM-08)": [
        (C, "const std::uint32_t quarter = presc + 1u;", "const std::uint32_t quarter = presc ? presc : 1u;")],
    "provisional-label-kept": [
        (V, "    own_param(i2cm_params.clock_stretch);\n}\n\nvoid lt::",
         "    own_param(i2cm_params.clock_stretch);\n"
         "    deviation(\"PROVISIONAL-I2C-STATUS-PHASE\", \"provisional\");\n}\n\nvoid lt::")],
    "ut-provisional-label-kept": [
        (V, "    own_param(i2cm_params.clock_stretch);\n}\n\nvoid ut::",
         "    own_param(i2cm_params.clock_stretch);\n"
         "    deviation(\"PROVISIONAL-I2C-STATUS-PHASE\", \"provisional\");\n}\n\nvoid ut::")],
    "byte-after-nack-blocked (I2CM-03)": [
        (C, "regs::status core::admit_write(const regs::write_plan&) const {",
         "regs::status core::admit_write(const regs::write_plan& p) const {"),
        (C, "    // not one of them, so it runs (I2CM-03).\n    return regs::status::ok;",
         "    if (p.id == ids::CMD && !busy_ && (reg(ids::STATUS) & ids::STATUS_ACK_ERR_MASK) &&\n"
         "        (p.wdata & (ids::CMD_WRITE_MASK | ids::CMD_READ_MASK)))\n"
         "        return regs::status::blocked;\n    return regs::status::ok;")],
    "read-after-nack-blocked (I2CM-03)": [
        (C, "regs::status core::admit_write(const regs::write_plan&) const {",
         "regs::status core::admit_write(const regs::write_plan& p) const {"),
        (C, "    // not one of them, so it runs (I2CM-03).\n    return regs::status::ok;",
         "    if (p.id == ids::CMD && !busy_ && (reg(ids::STATUS) & ids::STATUS_ACK_ERR_MASK) &&\n"
         "        (p.wdata & ids::CMD_READ_MASK))\n"
         "        return regs::status::blocked;\n    return regs::status::ok;")],
    "byte-after-nack-ignored (I2CM-03)": [
        (C, "    c.op = *op;\n",
         "    c.op = *op;\n"
         "    if ((c.op == operation::write || c.op == operation::read) &&\n"
         "        (reg(ids::STATUS) & ids::STATUS_ACK_ERR_MASK))\n"
         "        return;\n")],

    # ---- I2CM-04, I2CM-06: stores while busy --------------------------------------------------
    "cmd-accepted-while-busy (I2CM-04)": [
        (C, "if (busy_before) ++counts_.cmd_ignored_busy; // I2CM-04\n"
            "            else start_command(*p, ctrl_before, sink);",
         "start_command(*p, ctrl_before, sink);")],
    "cmd-accepted-on-completion-edge (I2CM-04)": [
        (C, "if (busy_before) ++counts_.cmd_ignored_busy;", "if (busy_) ++counts_.cmd_ignored_busy;")],
    "config-accepted-while-busy (I2CM-06)": [
        (C, "if (busy_before) ++counts_.config_ignored_busy;\n            else bank_.apply(*p);",
         "bank_.apply(*p);")],
    "txdata-refused-while-busy (I2CM-06)": [
        (C, "bank_.apply(*p); // I2CM-06: TXDATA", "if (!busy_before) bank_.apply(*p); // TXDATA")],
    "rxdata-not-loaded": [
        (C, "bank_.apply_hw(ids::RXDATA, r.data, ids::RXDATA_DATA_MASK);",
         "bank_.apply_hw(ids::RXDATA, r.data & 0u, ids::RXDATA_DATA_MASK);")],

    # ---- reset --------------------------------------------------------------------------------
    "reset-keeps-command (RST-01)": [
        (C, "        busy_ = false;\n        stretch_pending_ = false;\n",
         "        stretch_pending_ = false;\n")],
    "reset-keeps-bus-active (RST-01)": [
        (C, "        ack_pending_ = false;\n        bus_active_ = false;\n", "        ack_pending_ = false;\n")],
    "reset-does-not-let-go (RST-01)": [
        (C, "        if (valid_ && (busy_ || !scl_high_)) sink.emit(out_port_release, 1u);\n", "")],
    "reset-lets-go-only-in-a-command (RST-01)": [
        (C, "if (valid_ && (busy_ || !scl_high_)) sink", "if (valid_ && busy_) sink")],
    "reset-lets-go-only-between-commands (RST-01)": [
        (C, "if (valid_ && (busy_ || !scl_high_)) sink", "if (valid_ && !scl_high_) sink")],
    "reset-lets-go-of-an-idle-bus (RST-01)": [
        (C, "if (valid_ && (busy_ || !scl_high_)) sink", "if (valid_) sink")],
    "only-one-device-hears-the-release (RST-01)": [
        (V, "for (int i = 0; i < bus.size(); ++i) bus[i]->release(delay);",
         "if (bus.size()) bus[0]->release(delay);")],
    "release-at-kernel-time (E6)": [
        (V, "bus[i]->release(delay);", "bus[i]->release(0.0 * delay);")],
    "lt-release-unknown (RST-01)": [
        (V, "void lt::deliver_to_devices(const output_record& r, const sc_time& delay) {\n"
            "    if (let_go(r, delay)) return;\n",
         "void lt::deliver_to_devices(const output_record& r, const sc_time& delay) {\n")],
    "ut-release-unknown (RST-01)": [
        (V, "void ut::deliver_to_devices(const output_record& r, const sc_time& delay) {\n"
            "    if (let_go(r, delay)) return;\n",
         "void ut::deliver_to_devices(const output_record& r, const sc_time& delay) {\n")],
    "boot-hold-resets (RST-02)": [
        (C, "    if (!valid_) return; // before",
         "    if (in.ctrl.boot_hold) { bank_.reset(); busy_ = false; }\n    if (!valid_) return; // before"),
        (C, "    if (!valid_ || n == 0 || !busy_) return;",
         "    if (ctrl.boot_hold) { bank_.reset(); busy_ = false; }\n    if (!valid_ || n == 0 || !busy_) return;")],

    # ---- the bus port: wired-AND and timing (E6) ----------------------------------------------
    "ack-from-last-device": [
        (V, "combined.ack = combined.ack || w.ack;", "combined.ack = w.ack;")],
    "read-from-last-device": [
        (V, "combined.data = std::uint8_t(combined.data & d.data);", "combined.data = d.data;")],
    "hold-rounded-up (I2CM-07)": [
        (V, "= stretch[b].value() / period.value();",
         "= (stretch[b].value() + period.value() - 1) / period.value();")],
    "hold-added-whole (I2CM-07)": [
        (V, "total += q1_wait_clocks(presc, held > cap ? cap : held) - unstretched;",
         "total += (held > cap ? cap : held) + 0u * unstretched;")],
    "hold-added-to-the-wait (I2CM-07)": [
        (V, "total += q1_wait_clocks(presc, held > cap ? cap : held) - unstretched;",
         "total += q1_wait_clocks(presc, held > cap ? cap : held) + 0u * unstretched;")],
    "idle-bit-0-hold-short (I2CM-07)": [
        (V, "unstretched = b == 0 && scl_high ? 0 : own_wait;", "unstretched = own_wait;")],
    "idle-command-holds-long (I2CM-07)": [
        (V, "unstretched = b == 0 && scl_high ? 0 : own_wait;", "unstretched = scl_high ? 0 : own_wait;")],
    "low-bit-0-hold-long (I2CM-07)": [
        (V, "unstretched = b == 0 && scl_high ? 0 : own_wait;", "unstretched = b == 0 ? 0 : own_wait;")],
    "hold-of-the-last-bit-only (I2CM-07)": [
        (V, "total += q1_wait_clocks(presc, held > cap ? cap : held) - unstretched;",
         "total = q1_wait_clocks(presc, held > cap ? cap : held) - unstretched;")],
    "hold-uncapped (I2CM-02)": [
        (V, "held > cap ? cap : held", "held > cap ? held : held")],
    "write-stretch-ignored (I2CM-02)": [
        (V, "            for (unsigned b = 0; b < byte_bits; ++b) widen(b, w.stretch[b]);\n", "")],
    "read-stretch-ignored (I2CM-02)": [
        (V, "            for (unsigned b = 0; b < byte_bits; ++b) widen(b, d.stretch[b]);\n", "")],
    "start-stretch-ignored (I2CM-02)": [
        (V, "widen(0, bus[i]->start(delay, timing));", "bus[i]->start(delay, timing);")],
    "stop-stretch-ignored (I2CM-02)": [
        (V, "widen(0, bus[i]->stop(delay, timing));", "bus[i]->stop(delay, timing);")],
    "stretch-from-last-device (I2CM-02)": [
        (V, "if (s > stretch[b]) stretch[b] = s;", "stretch[b] = s;")],
    "devices-told-at-kernel-time (E6)": [
        (V, "bus[i]->start(delay, timing)", "bus[i]->start(SC_ZERO_TIME, timing)")],
    "timing-quarter-is-presc (I2CM-07)": [
        (V, "const bus_timing timing{period, presc + 1u, own_wait, sync_clocks, scl_high};", "const bus_timing timing{period, presc, own_wait, sync_clocks, scl_high};")],
    "timing-wait-dropped (I2CM-07)": [
        (V, "const bus_timing timing{period, presc + 1u, own_wait, sync_clocks, scl_high};", "const bus_timing timing{period, presc + 1u, 0u * own_wait, sync_clocks, scl_high};")],
    "timing-idle-bus-not-told (I2CM-07)": [
        (V, "const bus_timing timing{period, presc + 1u, own_wait, sync_clocks, scl_high};", "const bus_timing timing{period, presc + 1u, own_wait, sync_clocks, scl_high && false};")],
    "timing-clock-dropped": [
        (V, "const bus_timing timing{period, presc + 1u, own_wait, sync_clocks, scl_high};", "const bus_timing timing{SC_ZERO_TIME, presc + 1u, own_wait, sync_clocks, scl_high};")],
    "timing-idle-bus-not-latched (I2CM-07)": [
        (C, "    started_high_ = scl_high_;\n", "")],
    "timing-presc-not-latched (I2CM-07)": [
        (C, "    presc_ = presc;\n", "")],
    "lt-reply-at-kernel-time (E6)": [
        (V, "engine_.record_input(in_port_reply, (sc_time_stamp() + delay).value(), combined.pack());",
         "engine_.record_input(in_port_reply, sc_time_stamp().value(), combined.pack());")],
    "ut-reply-dropped": [
        (V, "record_device_input(in_port_reply, pending_reply_, i2cm_core.remaining());",
         "record_device_input(in_port_reply, 0, i2cm_core.remaining());")],
    "ut-deviation-missing": [
        (V, "    deviation(\"UT-COMMAND-INSTANT\",", "    if (false) deviation(\"UT-COMMAND-INSTANT\",")],
    "sync-latency-deviation-kept": [
        (V, "    if (saturated_stretches() != saturated_before)\n",
         "    deviation(\"LT-I2C-NO-SYNC-LATENCY\", \"no latency\");\n"
         "    if (saturated_stretches() != saturated_before)\n")],
    "saturation-silent": [
        (V, "    if (total > reply::max_stretch) ++saturated_;\n", "")],
    "saturation-ignores-sync-clocks (I2CM-07)": [
        (V, "    if (total > reply::max_stretch) ++saturated_;\n",
         "    if (total > reply::max_stretch + sync_clocks) ++saturated_;\n")],

    # ---- parameters (C5) and statistics (C9) --------------------------------------------------
    "presc-reset-accepted (C5)": [
        (V, "if (presc_reset.get_value() != generated_presc_reset_) {",
         "if (presc_reset.get_value() != generated_presc_reset_ && false) {")],
    "clock-stretch-off-accepted (C5)": [
        (V, "if (!clock_stretch.get_value()) {", "if (!clock_stretch.get_value() && false) {")],
    "stretch-not-counted (C9)": [
        (C, "    counts_.stretch_cycles += s;\n", "")],
    "ut-cycles-numeric (C3, C9)": [
        (V, "    if (timed) o << v;\n    else o << \"\\\"n/a (UT)\\\"\";", "    (void)timed;\n    o << v;")],
    "lt-cycles-unavailable (C9)": [
        (V, "write_core_stats(o, i2cm_core.counted(), true);",
         "write_core_stats(o, i2cm_core.counted(), false);")],
    "stats-swapped (C9)": [
        (V, "<< \",\\\"cmd_ignored_disabled\\\":\" << c.cmd_ignored_disabled",
         "<< \",\\\"cmd_ignored_disabled\\\":\" << c.cmd_ignored_busy")],

    # ---- the I2C register test device ---------------------------------------------------------
    "device-acks-any-address (I2CS-01)": [
        (R, "if ((byte >> 1) != address_) {", "if ((byte >> 1) != address_ && false) {")],
    "device-pointer-mod-8 (I2CS-05)": [
        (R, "pointer_ = byte % register_count;", "pointer_ = byte % 8u;")],
    "device-pointer-reset-on-start": [
        (R, "state_ = state::address; // the pointer", "state_ = state::address; pointer_ = 0; //")],
    "device-read-not-advancing": [
        (R, "        pointer_ = (pointer_ + 1) % register_count;\n        ++reads_;",
         "        ++reads_;")],
    "device-stretches-reads": [
        (R, "        r.data = regs_[pointer_];\n",
         "        r.data = regs_[pointer_];\n        r.stretch[ip::i2cm::ack_bit] = stretch_;\n")],
    "device-never-stretches (I2CM-02)": [
        (R, "        r.stretch[ip::i2cm::ack_bit] = stretch_;\n", "")],
}

if __name__ == "__main__":
    mutate.main(MUTANTS)
