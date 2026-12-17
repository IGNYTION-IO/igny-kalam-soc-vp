#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-27
# Description : Mutation proofs for the SPI master and the SPI loopback device.
# =============================================================================
"""Mutation proof for the SPI master: the section 8 table check, SPIM-01 to SPIM-07, reset
(RST-01, RST-02, R4), the closed form, the device ports' timing and routing (E6), the parameters
(C5) and the statistics (C9).

Usage: python3 -I -B mutations.py --root <repository root> --scratch <empty directory>
       --cmake <cmake> --make <make> --cxx <c++ compiler> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

C = "ip/spim/src/spim_core.cpp"
V = "ip/spim/src/spim_views.cpp"
L = "devices/spi_loopback/include/kalam/devices/spi_loopback.hpp"

MUTANTS = {
    # ---- the section 8 table ------------------------------------------------------------------
    "bank-kind-unchecked": [
        (C, "if (std::strcmp(desc.ip, \"spi_master\") != 0) throw",
         "if (std::strcmp(desc.ip, \"spi_master\") != 0 && false) throw")],
    "ctrl-mask-unchecked": [
        (C, "r[ids::CTRL].writable_mask != 0x3Fu ||", "false ||")],
    "txdata-effect-unchecked": [
        (C, "!is(r[ids::TXDATA], 0x08, access::wo,\n"
            "            write_effect::start_byte_transfer_if_enabled_and_not_busy) ||", "false ||")],
    "rxdata-read-effect-unchecked": [
        (C, "r[ids::RXDATA].on_read != read_effect::clear_rx_valid ||", "false ||")],
    "status-busy-unchecked": [
        (C, "r[ids::STATUS].computed_mask != ids::STATUS_BUSY_MASK ||", "false ||")],

    # ---- SPIM-01: modes and bit order ---------------------------------------------------------
    "lsb-first-ignored-on-mosi (SPIM-01)": [
        (C, "                                    ctrl_before & ids::CTRL_LSB_FIRST_MASK);",
         "                                    false);")],
    "lsb-first-ignored-on-miso (SPIM-01)": [
        (C, "wire_order(std::uint8_t(miso & 0xFFu), lsb)",
         "wire_order(std::uint8_t(miso & 0xFFu), lsb && false)")],
    "bit-reverse-off-by-one (SPIM-01)": [
        (C, "r = std::uint8_t(r | (0x80u >> i));", "r = std::uint8_t(r | (0x40u >> i));")],
    "cpha-from-cpol (SPIM-01)": [
        (C, "t.cpha = ctrl_before & ids::CTRL_CPHA_MASK;", "t.cpha = ctrl_before & ids::CTRL_CPOL_MASK;")],
    "cpol-dropped (SPIM-01)": [
        (C, "t.cpol = ctrl_before & ids::CTRL_CPOL_MASK;", "t.cpol = false;")],

    # ---- SPIM-02, SPIM-06: BUSY and duration --------------------------------------------------
    "busy-not-reported (SPIM-02)": [
        (C, "busy_ ? ids::STATUS_BUSY_MASK : 0u", "0u")],
    "duration-without-plus-one (SPIM-06)": [
        (C, "remaining_ = t.clocks();", "remaining_ = 16u * t.clkdiv + (t.clkdiv == 0);")],
    "duration-one-short (SPIM-06)": [
        (C, "completes = --remaining_ == 0;", "completes = --remaining_ <= 1;")],
    "closed-form-one-short (contract 3)": [
        (C, "    if (n >= remaining_) {", "    if (n + 1 >= remaining_) {")],
    "rx-valid-not-set (SPIM-06)": [
        (C, "    bank_.apply_hw(ids::STATUS, ids::STATUS_RX_VALID_MASK, ids::STATUS_RX_VALID_MASK);\n",
         "")],
    "rxdata-not-loaded (SPIM-06)": [
        (C, "                   ids::RXDATA_DATA_MASK);\n", "                   0u);\n")],

    # ---- SPIM-03, SPIM-05, section 8: ignored writes ------------------------------------------
    "config-applied-while-busy (SPIM-03)": [
        (C, "            if (busy_before) ++counts_.config_ignored_busy;\n            else bank_.apply(*p);",
         "            bank_.apply(*p);")],
    "busy-test-after-completion (SPIM-03)": [
        (C, "            if (busy_before) ++counts_.config_ignored_busy;",
         "            if (busy_) ++counts_.config_ignored_busy;")],
    "tx-accepted-while-busy (section 8)": [
        (C, "            if (busy_before) {\n                ++counts_.tx_ignored_busy;",
         "            if (busy_before && false) {\n                ++counts_.tx_ignored_busy;")],
    "tx-accepted-while-disabled (SPIM-05)": [
        (C, "} else if (!(ctrl_before & ids::CTRL_EN_MASK)) {",
         "} else if (!(ctrl_before & ids::CTRL_EN_MASK) && false) {")],

    # ---- SPIM-04: chip selects ----------------------------------------------------------------
    "select-without-cs-assert (SPIM-04)": [
        (C, "    if (!(c & ids::CTRL_CS_ASSERT_MASK)) return cs_n_idle;\n", "")],
    "cs-sel-inverted (SPIM-04)": [
        (C, "((c & ids::CTRL_CS_SEL_MASK) ? 0x2u : 0x1u)", "((c & ids::CTRL_CS_SEL_MASK) ? 0x1u : 0x2u)")],
    "cs-republished-every-edge (SPIM-04)": [
        (C, "if (!cs_published_ || cs != last_cs_n_) sink.emit", "sink.emit")],
    "no-power-on-select (R2)": [
        (C, "    sink.emit(out_port_cs_n, last_cs_n_);\n}", "    (void)sink;\n}")],

    # ---- SPIM-07, KSB-03: RX_VALID ------------------------------------------------------------
    "read-clears-after-completion (SPIM-07)": [
        (C, "    // SPIM-07: a completion on the clock RXDATA is read wins, so RX_VALID ends set.\n"
            "    if (completes) complete(in.inputs[in_port_miso]);\n", ""),
        (C, "    if (const auto* r = in.receipt) {",
         "    if (completes) complete(in.inputs[in_port_miso]);\n    if (const auto* r = in.receipt) {")],
    "read-does-not-clear (KSB-03)": [
        (C, "        bank_.apply_hw(ids::STATUS, 0, ids::STATUS_RX_VALID_MASK); // KSB-03, SPIM-07\n", "")],
    "start-clears-rx-valid (SPIM-07)": [
        (C, "                busy_ = true;\n",
         "                busy_ = true;\n                bank_.apply_hw(ids::STATUS, 0, ids::STATUS_RX_VALID_MASK);\n")],

    # ---- reset (RST-01, RST-02, R4) -----------------------------------------------------------
    "reset-keeps-transfer (RST-01)": [
        (C, "        bank_.reset();\n        busy_ = false;", "        bank_.reset();")],
    "boot-hold-resets (RST-02)": [
        (C, "    if (!valid_) return; // before",
         "    if (in.ctrl.boot_hold) { bank_.reset(); busy_ = false; }\n    if (!valid_) return; // before"),
        (C, "    if (!valid_ || n == 0 || !busy_) return;",
         "    if (ctrl.boot_hold) { bank_.reset(); busy_ = false; }\n    if (!valid_ || n == 0 || !busy_) return;")],
    "never-ready": [
        (C, "        valid_ = true;\n", "")],

    # ---- device ports (E6) --------------------------------------------------------------------
    "transfer-delay-dropped (E6)": [
        (V, "miso = port(std::uint32_t(sel))->transfer(f, delay);",
         "miso = port(std::uint32_t(sel))->transfer(f, SC_ZERO_TIME);")],
    "select-delay-dropped (E6)": [
        (V, "port(i)->chip_select(sel == 1, delay);", "port(i)->chip_select(sel == 1, SC_ZERO_TIME);")],
    "transfer-to-wrong-select (E6)": [
        (V, "miso = port(std::uint32_t(sel))->transfer(f, delay);",
         "miso = port(std::uint32_t(sel ^ 1))->transfer(f, delay);")],
    "unselected-reads-ff": [
        (V, "        miso = 0;\n        ++undriven_;", "        miso = 0xFF;\n        ++undriven_;")],
    "frame-clock-wrong": [
        (V, "    f.clock = period;\n", "    f.clock = SC_ZERO_TIME;\n")],
    "frame-half-without-plus-one (SPIM-06)": [
        (V, "f.half = std::uint32_t(t.clkdiv) + 1u;", "f.half = std::uint32_t(t.clkdiv);")],
    "frame-duration-wrong": [
        (V, "f.duration = period * static_cast<double>(t.clocks());",
         "f.duration = period * static_cast<double>(t.clkdiv + 1);")],
    "lt-reply-at-kernel-time (E6)": [
        (V, "engine_.record_input(in_port_miso, (sc_time_stamp() + delay).value(), miso);",
         "engine_.record_input(in_port_miso, sc_time_stamp().value(), miso);")],
    "ut-reply-dropped": [
        (V, "record_device_input(in_port_miso, pending_miso_, spim_core.remaining());",
         "record_device_input(in_port_miso, 0, spim_core.remaining());")],
    "ut-deviation-missing": [
        (V, "    deviation(\"UT-TRANSFER-INSTANT\",", "    if (false) deviation(\"UT-TRANSFER-INSTANT\",")],

    # ---- parameters (C5) and statistics (C9) --------------------------------------------------
    "chip-selects-accepted (C5)": [
        (V, "if (chip_selects.get_value() != spim::chip_selects) {",
         "if (chip_selects.get_value() != spim::chip_selects && false) {")],
    "clkdiv-reset-accepted (C5)": [
        (V, "if (clkdiv_reset.get_value() != generated_clkdiv_reset_) {",
         "if (clkdiv_reset.get_value() != generated_clkdiv_reset_ && false) {")],
    "busy-cycles-not-counted (C9)": [
        (C, "        ++counts_.busy_cycles;\n", "")],
    "undriven-not-counted (C9)": [
        (V, "        miso = 0;\n        ++undriven_;", "        miso = 0;")],
    "ut-busy-cycles-numeric (C3, C9)": [
        (V, "    if (timed) o << v;\n    else o << \"\\\"n/a (UT)\\\"\";", "    (void)timed;\n    o << v;")],
    "lt-busy-cycles-unavailable (C9)": [
        (V, "write_core_stats(o, spim_core.counted(), true);",
         "write_core_stats(o, spim_core.counted(), false);")],
    "stats-swapped (C9)": [
        (V, "<< c.tx_ignored_disabled << \",\\\"tx_ignored_busy\\\":\" << c.tx_ignored_busy",
         "<< c.tx_ignored_busy << \",\\\"tx_ignored_busy\\\":\" << c.tx_ignored_disabled")],

    # ---- the loopback test device -------------------------------------------------------------
    "loopback-inverts": [
        (L, "return f.mosi; // wire order", "return std::uint8_t(~f.mosi); // wire order")],
}

if __name__ == "__main__":
    mutate.main(MUTANTS)
