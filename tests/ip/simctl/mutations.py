#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-27
# Description : Mutation proofs for the simulation control block.
# =============================================================================
"""Mutation proof for simulation control: the section 7 table check, SIM-01 PUTC and EXIT records
at the commit edge (CORE-13), reset cancellation (R4), the host ports' timing and binding (E6, C8)
and the statistics (C9).

Usage: python3 -I -B mutations.py --root <repository root> --scratch <empty directory>
       --cmake <cmake> --make <make> --cxx <c++ compiler> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

C = "ip/simctl/src/simctl_core.cpp"
V = "ip/simctl/src/simctl_views.cpp"

MUTANTS = {
    # ---- the section 7 table ------------------------------------------------------------------
    "bank-kind-unchecked": [
        (C, "if (std::strcmp(desc.ip, \"simctl\") != 0) throw",
         "if (std::strcmp(desc.ip, \"simctl\") != 0 && false) throw")],
    "putc-offset-unchecked": [
        (C, "if (putc.offset != 0x00 ||", "if ((putc.offset != 0x00 && false) ||")],
    "putc-mode-unchecked": [
        (C, "putc.mode != regs::access::wo ||", "(putc.mode != regs::access::wo && false) ||")],
    "putc-effect-unchecked": [
        (C, "putc.on_write != regs::write_effect::emit_low_byte_in_simulation_ignore_in_silicon ||",
         "false ||")],
    "exit-offset-unchecked": [
        (C, "exit.offset != 0x04 ||", "(exit.offset != 0x04 && false) ||")],
    "exit-mode-unchecked": [
        (C, "exit.mode != regs::access::wo ||", "(exit.mode != regs::access::wo && false) ||")],
    "exit-effect-unchecked": [
        (C, "exit.on_write != regs::write_effect::end_simulation_zero_pass_other_fail_ignore_in_silicon)",
         "false)")],

    # ---- SIM-01, CORE-13: records at the commit edge -------------------------------------------
    "putc-not-masked (SIM-01)": [
        (C, "sink.emit(out_port_putc, p->wdata & ids::PUTC_CHARACTER_MASK);",
         "sink.emit(out_port_putc, p->wdata);")],
    "putc-on-exit-port (SIM-01)": [
        (C, "sink.emit(out_port_putc, p->wdata", "sink.emit(out_port_exit, p->wdata")],
    "putc-dropped (SIM-01)": [
        (C, "sink.emit(out_port_putc, p->wdata & ids::PUTC_CHARACTER_MASK);", ";")],
    "exit-on-putc-port (SIM-01)": [
        (C, "sink.emit(out_port_exit, p->wdata", "sink.emit(out_port_putc, p->wdata")],
    "exit-code-truncated (SIM-01)": [
        (C, "p->wdata & ids::EXIT_CODE_MASK", "p->wdata & 0xFFu")],
    "exit-dropped (SIM-01)": [
        (C, "sink.emit(out_port_exit, p->wdata & ids::EXIT_CODE_MASK);", ";")],
    "reset-edge-reports-exit (R4)": [
        (C, "        valid_ = true;\n        return;",
         "        valid_ = true;\n        sink.emit(out_port_exit, 0);\n        return;")],
    "never-ready": [
        (C, "        valid_ = true;\n", "")],

    # ---- host ports (E6, C8) --------------------------------------------------------------------
    "putc-delay-dropped (E6)": [
        (V, "console[i]->put_char(static_cast<std::uint8_t>(r.value), delay);",
         "console[i]->put_char(static_cast<std::uint8_t>(r.value), SC_ZERO_TIME);")],
    "exit-delay-dropped (E6)": [
        (V, "exit_out[i]->exit_request(r.value, delay);",
         "exit_out[i]->exit_request(r.value, SC_ZERO_TIME);")],
    "exit-not-delivered (C8)": [
        (V, "for (int i = 0; i < exit_out.size(); ++i)",
         "for (int i = 0; i < exit_out.size() && false; ++i)")],
    "exit-delivered-to-console (C8)": [
        (V, "exit_out[i]->exit_request(r.value, delay);",
         "exit_out[i]->exit_request(r.value, delay);\n"
         "        for (int j = 0; j < console.size(); ++j) console[j]->put_char(0, delay);")],
    "console-not-delivered": [
        (V, "for (int i = 0; i < console.size(); ++i)",
         "for (int i = 0; i < console.size() && false; ++i)")],
    "unbound-exit-accepted (C8)": [
        (V, "    if (exit_out.size() == 0)\n", "    if (exit_out.size() == 0 && false)\n")],

    # ---- statistics (C9) ------------------------------------------------------------------------
    "characters-not-counted (C9)": [
        (V, "        ++characters_;\n", "")],
    "stats-swapped (C9)": [
        (V, "<< characters_ << \",\\\"exit_requests\\\":\" << exit_requests_",
         "<< exit_requests_ << \",\\\"exit_requests\\\":\" << characters_")],
}

if __name__ == "__main__":
    mutate.main(MUTANTS)
