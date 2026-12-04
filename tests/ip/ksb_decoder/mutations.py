#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-26
# Description : Mutation proofs for the KSB address decoder.
# =============================================================================
"""Mutation proof for the KSB address decoder (B10), and for the shared view's IP-specific
statistics hook it introduced: MAP-01 selection and aliasing, MAP-02 and MAP-07 answers, KSB-05
routing to exactly one slave, and the C1.2, C1.5', C1.8 and C9 rules.

Usage: python3 -I -B mutations.py --root <repository root> --scratch <empty directory>
       --cmake <cmake> --make <make> --cxx <c++ compiler> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

C = "ip/ksb_decoder/src/decoder_core.cpp"
V = "ip/ksb_decoder/src/decoder_views.cpp"
B = "ip/common/src/view.cpp"

MUTANTS = {
    # ---- selection (MAP-01, MAP-02, MAP-07) ----------------------------------------------------
    "region-bits-wrong (MAP-01)": [
        (C, "    switch (address >> 28) {", "    switch (address >> 27) {")],
    "slot-bits-wrong (MAP-01)": [
        (C, "const unsigned slot = (address >> 8) & 0xF;", "const unsigned slot = (address >> 4) & 0xF;")],
    "dmem-not-aliased (MAP-01, MAP-05)": [
        (C, "address & (dmem_bytes_ - 1), \"MAP-01\"", "address & 0x0FFFFFFF, \"MAP-01\"")],
    "peripheral-offset-unmasked (C1.2)": [
        (C, "address & 0xFF, \"MAP-01\"", "address & 0xFFF, \"MAP-01\"")],
    "peripheral-high-bits-not-ignored (MAP-01)": [
        (C, "        if (occupied_[slot]) return",
         "        if (occupied_[slot] && (address & 0x0FFFF000) == 0) return")],
    "imem-region-reaches-dmem (MAP-07)": [
        (C, "        return {target::unmapped, 0, address, \"MAP-07\"};",
         "        return {target::dmem, 0, address & (dmem_bytes_ - 1), \"MAP-07\"};")],
    "free-slot-selected (MAP-02)": [
        (C, "        if (occupied_[slot]) return", "        if (occupied_[slot] || slot < 8) return")],
    "unmapped-region-reaches-dmem (MAP-02)": [
        (C, "    default:\n        return {target::unmapped, 0, address, \"MAP-02\"};",
         "    default:\n        return {target::dmem, 0, address & (dmem_bytes_ - 1), \"MAP-02\"};")],
    "dmem-size-unchecked": [
        (C, "    if (dmem_bytes < 4 || (dmem_bytes & (dmem_bytes - 1)) != 0)",
         "    if (dmem_bytes < 4)")],
    "slot-range-unchecked": [
        (C, "        if (s >= slot_count)", "        if (s > slot_count + 1)")],
    "slot-duplicate-accepted": [
        (C, "        if (occupied_.at(s))\n            throw",
         "        if (occupied_.at(s) && false)\n            throw")],

    # ---- the decoder's own answer (MAP-02, C1.5', C1.6) ----------------------------------------
    "unmapped-load-nonzero (MAP-02)": [
        (C, "    return {regs::status::ok, 0, true, nullptr}; // MAP-02",
         "    return {regs::status::ok, 0xFFFFFFFFu, true, nullptr}; // MAP-02")],
    "unmapped-misaligned-accepted (C1.5')": [
        (C, "        if (address % length != 0) return contract;",
         "        if (address % length != 0 && false) return contract;")],
    "unmapped-enable-outside-accepted (C1.5')": [
        (C, "        if (enables >> length) return contract; // an enable outside the access",
         "        if ((enables >> length) && false) return contract;")],
    "unmapped-odd-length-accepted (C1.5')": [
        (C, "        if (length != 1 && length != 2 && length != 4) return contract;\n"
            "        if (address % length",
         "        if (length > 4) return contract;\n        if (address % length")],
    "unmapped-debug-read-transfers (C1.6)": [
        (C, "    case regs::op::debug_read: // nothing to read: zero bytes transferred (C1.6)\n"
            "        return {regs::status::hole, regs::invalid_id, nullptr};",
         "    case regs::op::debug_read: // nothing to read: zero bytes transferred (C1.6)\n"
         "        return {regs::status::ok, 0, nullptr};"),
        (C, "    return {regs::status::hole, 0, false, nullptr};",
         "    return {regs::status::ok, 0, true, nullptr};")],

    # ---- router (C1.2, C1.8, KSB-05, C2) -------------------------------------------------------
    "offset-not-applied (C1.2)": [
        (V, "    gp.set_address(r.offset);\n    to(r)->b_transport(gp, delay);",
         "    to(r)->b_transport(gp, delay);")],
    "address-not-restored (C1.8)": [
        (V, "    to(r)->b_transport(gp, delay);\n    gp.set_address(address);\n",
         "    to(r)->b_transport(gp, delay);\n")],
    "unmapped-forwarded-to-dmem (MAP-02, KSB-05)": [
        (V, "    return unmapped_;\n}", "    return dmem;\n}")],
    "wide-address-folded (C1.5')": [
        (V, "    if (address > 0xffffffffull) { // not a KSB address",
         "    if (address > 0xffffffffull && false) { // not a KSB address")],
    "decoder-adds-delay (C2)": [
        (V, "    gp.set_address(r.offset);\n    to(r)->b_transport(gp, delay);",
         "    gp.set_address(r.offset);\n    delay += sc_time(1, SC_NS);\n    to(r)->b_transport(gp, delay);")],
    "slave-response-overwritten (C1.8)": [
        (V, "    to(r)->b_transport(gp, delay);\n    gp.set_address(address);\n",
         "    to(r)->b_transport(gp, delay);\n    gp.set_response_status(tlm::TLM_OK_RESPONSE);\n"
         "    gp.set_address(address);\n")],
    "debug-offset-not-applied (C1.6)": [
        (V, "    gp.set_address(r.offset);\n    const unsigned int n", "    const unsigned int n")],
    "debug-address-not-restored (C1.6)": [
        (V, "    gp.set_address(address);\n    return n;", "    return n;")],
    "debug-wide-address-folded (C1.6)": [
        (V, "    if (address > 0xffffffffull) return unmapped_->transport_dbg(gp);",
         "    if (address > 0xffffffffull && false) return unmapped_->transport_dbg(gp);")],

    # ---- statistics (C9) ------------------------------------------------------------------------
    "unmapped-stats-swapped (C9)": [
        (V, "<< s.reads << \",\\\"unmapped_writes\\\":\" << s.writes",
         "<< s.writes << \",\\\"unmapped_writes\\\":\" << s.reads")],
    "ip-stats-hook-dropped (C9, shared view)": [
        (B, "    o << '}';\n    write_ip_stats(o);\n", "    o << '}';\n")],
}

if __name__ == "__main__":
    mutate.main(MUTANTS)
