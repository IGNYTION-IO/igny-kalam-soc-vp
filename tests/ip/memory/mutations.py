#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-26
# Description : Mutation proofs for the memories.
# =============================================================================
"""Mutation proof for the memories, and for the shared engine and view paths they introduced:
the access map, the boot backdoor (R6, R8 g) and the pure fetch port (MEM-01).

Usage: python3 -I -B mutations.py --root <repository root> --scratch <empty directory>
       --cmake <cmake> --make <make> --cxx <c++ compiler> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

C = "ip/memory/src/memory_core.cpp"
H = "ip/memory/include/kalam/ip/memory/memory_core.hpp"
V = "ip/memory/src/memory_views.cpp"
E = "ip/common/src/engine.cpp"
EH = "ip/common/include/kalam/ip/engine.hpp"
B = "ip/common/src/view.cpp"

MUTANTS = {
    # ---- memory cores --------------------------------------------------------------------------
    "reset-keeps-contents (MEM-04)": [
        (C, "        words_.assign(words_.size(), 0);\n        valid_ = true;",
         "        valid_ = true;")],
    "store-ignores-byte-enables (KSB-01)": [
        (C, "        if (enables & (1u << i)) mask |=", "        if ((enables | 0xF) & (1u << i)) mask |=")],
    "store-not-laned (MEM-03)": [
        (C, "(wdata << (8 * lane)) & mask, 0, wdata}", "wdata & mask, 0, wdata}")],
    "backdoor-not-laned (R6)": [
        (C, "    store(id, mask, (wdata << (8 * lane)) & mask);", "    store(id, mask, wdata & mask);")],
    "read-not-laned (KSB-02)": [
        (C, "words_[id] >> (8 * lane);", "words_[id] >> (0 * lane);")],
    "read-not-masked (C1.4)": [
        (C, "    if (length < 4) value &= (1u << (8 * length)) - 1;\n", "")],
    "misaligned-accepted (C1.4)": [
        (C, "    if (offset % length != 0 || offset >= size_) return contract;",
         "    if (offset >= size_) return contract;")],
    "window-not-checked (C1.2)": [
        (C, "    if (offset % length != 0 || offset >= size_) return contract;",
         "    if (offset % length != 0) return contract;")],
    "enable-outside-access-accepted (C1.4)": [
        (C, "    if (enables >> length) return contract;", "    if (enables >> (length + 4)) return contract;")],
    "fetch-does-not-alias (MEM-01)": [
        (C, "regs::reg_id((offset / 4) % words())", "regs::reg_id(offset / 4)")],
    "fetch-misaligned-accepted (MEM-01)": [
        (C, "        if (length != 4 || offset % 4 != 0 || enables != 0xF) return contract;",
         "        if (length != 4 || enables != 0xF) return contract;")],
    "imem-accepts-ksb-write (MAP-07, MEM-02)": [
        (C, "    case regs::op::debug_read:\n        return decode_in_array",
         "    case regs::op::write:\n    case regs::op::debug_read:\n        return decode_in_array")],
    "imem-backdoor-subword (MEM-02)": [
        (C, "        if (length != 4 || enables != 0xF) return contract;\n        return decode_in_array",
         "        return decode_in_array")],
    "memory-refuses-backdoor (R6)": [
        (H, "    bool accepts_debug_write() const override { return true; }",
         "    bool accepts_debug_write() const override { return false; }")],
    "dmem-size-domain-unbounded (MAP-05)": [
        (C, "    return bytes >= 256 && bytes <= 4096 && (bytes & (bytes - 1)) == 0;",
         "    return bytes >= 256 && (bytes & (bytes - 1)) == 0;")],
    "imem-size-domain-widened (MAP-05)": [
        (C, "    return bytes == 256 || bytes == 512 || bytes == 1024;",
         "    return bytes == 256 || bytes == 512 || bytes == 1024 || bytes == 2048;")],
    "unmodellable-size-accepted": [
        (C, "    if (size_bytes == 0 || size_bytes % 4 != 0 || size_bytes / 4 >= regs::invalid_id)\n"
            "        throw std::invalid_argument(\"memory size must be a positive multiple of 4 bytes\");\n",
         "")],

    # ---- memory views --------------------------------------------------------------------------
    "size-refusal-dropped (MAP-05)": [
        (V, "    if (allowed) return;", "    if (allowed || true) return;")],
    "fetch-port-accepts-write (MEM-01, MEM-02)": [
        (V, "    if (is_read) return e.port_read(offset, length, enables, cycle);",
         "    if (is_read || true) return e.port_read(offset, length, enables, cycle);")],
    "lt-fetch-through-ksb (MEM-01)": [
        (V, "    return fetch(engine_, is_read, offset, length, enables, cycle);\n}\n\nvoid imem::lt::",
         "    return lt_view_base::bus_access(is_read, offset, length, enables, 0, cycle);\n}\n\n"
         "void imem::lt::")],
    "ut-fetch-through-ksb (MEM-01)": [
        (V, "    return fetch(engine_, is_read, offset, length, enables, cycle);\n}\n\nvoid imem::ut::",
         "    return ut_view_base::bus_access(is_read, offset, length, enables, 0, cycle);\n}\n\n"
         "void imem::ut::")],

    "fetch-enable-guard-removed (MEM-01)": [
        (C, "        if (length != 4 || offset % 4 != 0 || enables != 0xF) return contract;",
         "        if (length != 4 || offset % 4 != 0) return contract;")],
    "fetch-drops-caller-enables (MEM-01, view)": [
        (V, "    if (is_read) return e.port_read(offset, length, enables, cycle);",
         "    if (is_read) return e.port_read(offset, length, std::uint8_t(enables | 0xF), cycle);")],

    # ---- shared engine and view (the ip/common revisions) --------------------------------------
    "port-read-rebuilds-enables (MEM-01, engine)": [
        (E, "    const auto d = map.decode(regs::op::read, offset, length, byte_enables);",
         "    const auto d = map.decode(regs::op::read, offset, length,\n"
         "                              std::uint8_t(byte_enables | ((1u << length) - 1)));")],
    "read-writes-disabled-bytes (TLM byte enables)": [
        (B, "                    if (enables & (1u << i)) data[i] = (r.rdata >> (8 * i)) & 0xff;",
         "                    data[i] = (r.rdata >> (8 * i)) & 0xff;")],
    "debug-read-writes-disabled-bytes (TLM byte enables)": [
        (B, "        if (enables & (1u << i)) data[i] = (r.value >> (8 * i)) & 0xff;",
         "        data[i] = (r.value >> (8 * i)) & 0xff;")],
    "backdoor-in-first-held-cycle (R8 g)": [
        (E, "    return prev.rst_n && now.rst_n && prev.boot_hold && now.boot_hold;",
         "    return (prev.rst_n || true) && now.rst_n && now.boot_hold;")],
    "backdoor-where-reset-meets-hold (R8 g, MEM-04)": [
        (E, "    return prev.rst_n && now.rst_n && prev.boot_hold && now.boot_hold;",
         "    return prev.boot_hold && now.boot_hold;")],
    "backdoor-after-release (R8 g)": [
        (E, "    return prev.rst_n && now.rst_n && prev.boot_hold && now.boot_hold;",
         "    return prev.rst_n && now.rst_n;")],
    "backdoor-before-first-reset (R8 g)": [
        (E, "    if (!reset_seen_ || c == 0 || !frame_.published(c)) return false;",
         "    if (c == 0 || !frame_.published(c)) return false;")],
    "backdoor-without-decode (R2)": [
        (E, "    const auto d = map.decode(regs::op::debug_write, offset, length, byte_enables);\n"
            "    if (d.st != regs::status::ok) {",
         "    const auto d = map.decode(regs::op::debug_write, offset, length, byte_enables);\n"
         "    if (false) {")],
    "backdoor-counted (C1.6)": [
        (E, "    map.debug_write(d.id, offset, length, byte_enables, wdata);",
         "    ++stats_.writes;\n    map.debug_write(d.id, offset, length, byte_enables, wdata);")],
    "peripheral-accepts-debug-write (R2, R5)": [
        (EH, "    bool accepts_debug_write() const override { return false; }",
         "    bool accepts_debug_write() const override { return true; }")],
    "refused-debug-write-reports-bytes (R2)": [
        (B, "                   ? len\n                   : 0;", "                   ? len\n                   : len;")],
    "port-read-before-reset (MEM-04)": [
        (E, "    if (!reset_seen_)\n        return refuse(fault_kind::initiator_contract, \"access-before-reset\",\n"
            "                      \"port read before",
         "    if (false)\n        return refuse(fault_kind::initiator_contract, \"access-before-reset\",\n"
         "                      \"port read before")],
    "port-read-not-counted (C9)": [
        (E, "    ++stats_.reads;\n    if (d.id < stats_.register_reads.size()) ++stats_.register_reads[d.id];\n"
            "    access_result r;\n    r.id = d.id;",
         "    if (d.id < stats_.register_reads.size()) ++stats_.register_reads[d.id];\n"
         "    access_result r;\n    r.id = d.id;")],
    "view-bypasses-bus-access (MEM-01)": [
        (B, "        r = bus_access(is_read,", "        r = view_base::bus_access(is_read,")],
}

if __name__ == "__main__":
    mutate.main(MUTANTS)
