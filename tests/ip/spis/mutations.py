#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-12-01
# Description : Mutation proofs for the SPI slave.
# =============================================================================
"""Mutation proof for the SPI slave: the section 8 table check, the SPI logic (SPIS-01 to SPIS-07,
SPIS-09, TOP-03), the section 6 commands (BOOT-01 to BOOT-05, MEM-02), the refusal of undefined
host commands, the host's drive, reset (RST-01), the closed form, the prediction, the LT and UT
views and their check of each answer, the boot port, the labels, the parameters (C5), the
statistics (C9) and the SPI boot host test device.

Usage: python3 -I -B mutations.py --root <repository root> --scratch <empty directory>
       --cmake <cmake> --make <make> --cxx <c++ compiler> [--only NAME]
"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import mutate  # noqa: E402  (tests/ip/mutate.py: the shared driver)

C = "ip/spis/src/spis_core.cpp"
H = "ip/spis/include/kalam/ip/spis/spis_core.hpp"
V = "ip/spis/src/spis_views.cpp"
B = "devices/spi_boot_host/include/kalam/devices/spi_boot_host.hpp"
E = "ip/common/src/engine.cpp"

MUTANTS = {
    # ---- the section 8 table ------------------------------------------------------------------
    "bank-kind-unchecked": [
        (C, 'if (std::strcmp(desc.ip, "spi_slave") != 0) throw',
         'if (std::strcmp(desc.ip, "spi_slave") != 0 && false) throw')],
    "mbox-table-unchecked": [
        (C, "if (!is(r[i], 4 * i, access::rw, write_effect::assign_host_wins_same_cycle) ||",
         "if (false ||")],
    "mbox-mask-unchecked": [
        (C, "r[i].writable_mask != 0xFFFFFFFFu || ", "")],
    "cfg-mask-unchecked": [
        (C, "r[ids::CFG].writable_mask != mode_mask ||", "false ||")],
    "status-w1c-unchecked": [
        (C, "r[ids::STATUS].w1c_mask != ids::STATUS_HOST_WROTE_MASK ||", "false ||")],
    "status-computed-unchecked": [
        (C, "r[ids::STATUS].computed_mask != ids::STATUS_SELECTED_MASK)", "false)")],

    # ---- TOP-03, SPIS-09: the synchronisers and the edges ---------------------------------------
    "sclk-one-flop-early (TOP-03)": [
        (C, "const bool sclk_rise = !b.s3 && b.s2;", "const bool sclk_rise = !b.s2 && b.s1;"),
        (C, "const bool sclk_fall = b.s3 && !b.s2;", "const bool sclk_fall = b.s2 && !b.s1;")],
    "cs-one-flop-early (TOP-03)": [
        (C, "const bool cs_fall = b.c3 && !b.c2;", "const bool cs_fall = b.c2 && !b.c1;"),
        (C, "const bool cs_rise = !b.c3 && b.c2;", "const bool cs_rise = !b.c2 && b.c1;")],
    "mosi-one-flop-early (TOP-03)": [
        (C, "(b.m2 ? 1u : 0u)); // MSB first", "(b.m1 ? 1u : 0u)); // MSB first")],
    "selected-one-flop-late (TOP-03)": [
        (C, "bus_.c2 ? 0u : ids::STATUS_SELECTED_MASK", "bus_.c3 ? 0u : ids::STATUS_SELECTED_MASK")],
    "selected-not-reported": [
        (C, "bus_.c2 ? 0u : ids::STATUS_SELECTED_MASK", "0u")],

    # ---- SPIS-01, SPIS-02, SPIS-05, SPIS-06: the modes and MISO --------------------------------
    "cpol-ignored (SPIS-01)": [
        (C, "const bool leading = cpol ? sclk_fall : sclk_rise;",
         "const bool leading = (cpol && false) ? sclk_fall : sclk_rise;")],
    "cpha-ignored (SPIS-01)": [
        (C, "const bool sample = cpha ? !leading : leading;",
         "const bool sample = (cpha && false) ? !leading : leading;")],
    "receive-lsb-first": [
        (C, "byte = std::uint8_t((b.rx << 1) | (b.m2 ? 1u : 0u)); // MSB first",
         "byte = std::uint8_t((b.rx >> 1) | (b.m2 ? 0x80u : 0u)); // MSB first")],
    "send-shift-stuck": [
        (C, "s.tx = b.bitcnt == 0 ? b.txn : std::uint8_t(b.tx << 1);",
         "s.tx = b.bitcnt == 0 ? b.txn : b.tx;")],
    "oe-held-after-deselect (SPIS-02)": [
        (C, "        s.active = false;\n        s.miso = false; // SPIS-09", "        s.miso = false;")],
    "sclk-before-cs-rise": [
        (C, "    } else if (cs_rise) {", "    } else if (cs_rise && !(sclk_rise || sclk_fall)) {")],
    "sclk-taken-with-cs-fall": [
        (C, "        s.active = true;\n        s.mode", "        s.active = true;\n        if (sclk_rise) s.bitcnt = 1;\n        s.mode"),
        (C, "        s.bitcnt = 0;\n        s.nbyte = 0;\n", "        if (!sclk_rise) s.bitcnt = 0;\n        s.nbyte = 0;\n")],
    "capture-before-core-store": [
        (C, "    int core_mbox = -1;", "    const reg_file old = file();\n    int core_mbox = -1;"),
        (C, "    // 2. One SPI event.\n    reg_file f = file();\n",
         "    // 2. One SPI event.\n    reg_file f = file();\n"
         "    for (unsigned i = 0; i < mailbox_words; ++i) f.mbox[i] = old.mbox[i];\n")],
    "miso-kept-at-deselect (SPIS-09)": [
        (C, "        s.miso = false; // SPIS-09\n", "")],
    "mode-live-not-latched (SPIS-05)": [
        (C, "const bool cpha = (b.mode & 0x1u) != 0, cpol = (b.mode & 0x2u) != 0;",
         "const bool cpha = (regs.cfg & 0x1u) != 0, cpol = (regs.cfg & 0x2u) != 0;")],
    "select-before-core-store (SPIS-05)": [
        (C, "    int core_mbox = -1;", "    reg_file f = file();\n    int core_mbox = -1;"),
        (C, "    // 2. One SPI event.\n    reg_file f = file();\n", "    // 2. One SPI event.\n")],
    "mode-not-forced (SPIS-06)": [
        (C, "s.mode = boot_hold ? 0 : std::uint8_t(regs.cfg & 0x3u);",
         "s.mode = std::uint8_t(regs.cfg & 0x3u);")],

    # ---- section 6, BOOT-01 to BOOT-05, MEM-02: the commands ------------------------------------
    "tx-kept-at-select (BOOT-05)": [
        (C, "        s.tx = 0;\n    } else if (cs_rise) {", "    } else if (cs_rise) {")],
    "read-data-from-byte-2 (BOOT-05)": [
        (C, "            if (m >= 3) {\n                const std::uint16_t d",
         "            if (m >= 2) {\n                const std::uint16_t d")],
    "id-byte-wrong (section 6)": [
        (C, "    case 3: return 0x53;", "    case 3: return 0x54;")],
    "id-one-byte-late (section 6)": [
        (C, "next = id_byte(m);", "next = id_byte(std::uint16_t(m - 1u));")],
    "unknown-command-uncounted (BOOT-01)": [
        (C, "ev.unknown_command = !is_known_command(byte);",
         "ev.unknown_command = !is_known_command(byte) && false;")],
    "discard-misses-word-start (BOOT-02)": [
        (C, "(((b.nbyte - 2u) & 3u) != 0 || b.bitcnt != 0)", "((b.nbyte - 2u) & 3u) != 0")],
    "imem-written-without-boot-hold (MEM-02)": [
        (C, "if (boot_hold) ev.imem_write = true;\n                    else ev.imem_ignored = true;",
         "ev.imem_write = true;")],
    "imem-index-not-advancing (section 6)": [
        (C, "s.index = std::uint8_t(b.index + 1u);", "s.index = b.index;")],
    "imem-word-byte-order (section 6)": [
        (C, "ev.imem_word = acc;", "ev.imem_word = __builtin_bswap32(acc);")],
    "mbox-word-byte-order (section 6)": [
        (C, "ev.mbox_word = acc;", "ev.mbox_word = __builtin_bswap32(acc);")],
    "read-imem-without-boot-hold (section 6)": [
        (C, "                        if (boot_hold) {\n                            if (!imem)",
         "                        if (true) {\n                            if (!imem)")],
    "read-imem-index-fixed (section 6)": [
        (C, "b.index + (std::uint16_t(b.nbyte + 1u - 3u) >> 2));", "b.index);")],

    # ---- host commands the Spec does not define: refused -----------------------------------------
    "index-taken-mod-16 (section 6)": [
        (C, "if (n == 1 && byte >= mailbox_words &&", "if (n == 1 && false &&"),
        (C, "                s.index = byte;\n                s.acc = 0;\n            } else if (n >= 2) {\n"
            "                const std::uint32_t acc = b.acc | (std::uint32_t(byte) << (8 * k));\n"
            "                if (k == 3) {\n                    // Written after",
         "                s.index = byte & 0xFu;\n                s.acc = 0;\n            } else if (n >= 2) {\n"
         "                const std::uint32_t acc = b.acc | (std::uint32_t(byte) << (8 * k));\n"
         "                if (k == 3) {\n                    // Written after")],
    "index-16-accepted (section 6)": [
        (C, "byte >= mailbox_words &&", "byte > mailbox_words &&")],
    "index-15-refused (section 6)": [
        (C, "byte >= mailbox_words &&", "byte >= mailbox_words - 1u &&")],
    "write-index-unchecked (section 6)": [
        (C, "(cmd == command::write_mbox || cmd == command::read_mbox)) {", "(cmd == command::read_mbox)) {")],
    "read-index-unchecked (section 6)": [
        (C, "(cmd == command::write_mbox || cmd == command::read_mbox)) {", "(cmd == command::write_mbox)) {")],
    "index-checked-for-every-command": [
        (C, "(cmd == command::write_mbox || cmd == command::read_mbox)) {", "true) {")],
    "index-refusal-outlives-transaction": [
        (C, "        s.bad_index = false;\n", "")],
    "index-refused-transaction-runs-on": [
        (C, "const bool ignored = s.bad_index || s.overlong;", "const bool ignored = s.overlong;")],
    "overlong-accepted": [
        (C, "if (n == max_transaction && !b.overlong) {", "if (false) {")],
    "overlong-one-byte-early": [
        (C, "if (n == max_transaction && !b.overlong) {", "if (n == max_transaction - 1u && !b.overlong) {")],
    "overlong-reported-for-each-byte": [
        (C, "if (n == max_transaction && !b.overlong) {", "if (n == max_transaction) {")],
    "overlong-outlives-transaction": [
        (C, "        s.overlong = false;\n", "")],
    "byte-65536-sends-data": [
        (C, "const bool silent = ignored || m >= max_transaction;", "const bool silent = ignored;")],
    "refused-index-counted-as-discard (BOOT-02)": [
        (C, "!b.bad_index && !b.overlong &&", "!b.overlong &&")],
    "overlong-counted-as-discard (BOOT-02)": [
        (C, "!b.bad_index && !b.overlong &&", "!b.bad_index &&")],
    "index-fault-not-raised": [
        (C, "    if (monitor_ && ev.undefined_index)", "    if (false)")],
    "overlong-fault-not-raised": [
        (C, "    if (monitor_ && ev.overlong) ", "    if (false) ")],
    "index-fault-names-the-wrong-command": [
        (V, "const bool write = cmd == command::write_mbox;", "const bool write = cmd != command::write_mbox;")],
    "lt-host-fault-dropped": [
        (V, "void lt::host_fault(const char* code, const std::string& detail, std::uint64_t edge) {\n",
         "void lt::host_fault(const char* code, const std::string& detail, std::uint64_t edge) {\n    if (edge) return;\n")],
    "ut-host-fault-dropped": [
        (V, "void ut::host_fault(const char* code, const std::string& detail, std::uint64_t edge) {\n",
         "void ut::host_fault(const char* code, const std::string& detail, std::uint64_t edge) {\n    if (edge) return;\n")],

    # ---- SPIS-03, SPIS-07: the mailbox ----------------------------------------------------------
    "mbox-index-not-advancing (SPIS-07)": [
        (C, "s.index = std::uint8_t((b.index + 1u) & 0xFu); // wraps 15 -> 0",
         "s.index = b.index; // wraps 15 -> 0")],
    "read-mbox-no-wrap (SPIS-07)": [
        (C, "s.snap = regs.mbox[(s.index + (d >> 2)) & 0xFu]; // wraps 15 -> 0",
         "s.snap = regs.mbox[std::min(unsigned(s.index + (d >> 2)), 15u)]; // wraps 15 -> 0")],
    "core-write-wins (SPIS-03)": [
        (C, "        bank_.apply_hw(regs::reg_id(ev.mbox_index), ev.mbox_word, 0xFFFFFFFFu);\n",
         "        bank_.apply_hw(regs::reg_id(ev.mbox_index), ev.mbox_word, 0xFFFFFFFFu);\n"
         "        if (p && core_mbox == int(ev.mbox_index)) bank_.apply(*p);\n")],
    "clear-wins (SPIS-07)": [
        (C, "        bank_.apply_hw(ids::STATUS, ids::STATUS_HOST_WROTE_MASK, ids::STATUS_HOST_WROTE_MASK);\n",
         "        bank_.apply_hw(ids::STATUS, ids::STATUS_HOST_WROTE_MASK, ids::STATUS_HOST_WROTE_MASK);\n"
         "        if (core_clear) bank_.apply_hw(ids::STATUS, 0, ids::STATUS_HOST_WROTE_MASK);\n")],
    "host-wrote-not-set (SPIS-07)": [
        (C, "        bank_.apply_hw(ids::STATUS, ids::STATUS_HOST_WROTE_MASK, ids::STATUS_HOST_WROTE_MASK);\n",
         "")],
    "imem-word-sets-host-wrote (section 8)": [
        (C, "        ++counts_.imem_words_written;\n",
         "        ++counts_.imem_words_written;\n"
         "        bank_.apply_hw(ids::STATUS, ids::STATUS_HOST_WROTE_MASK, ids::STATUS_HOST_WROTE_MASK);\n")],
    "ignored-imem-word-sets-host-wrote (section 8)": [
        (C, "    counts_.imem_words_ignored += ev.imem_ignored;\n",
         "    counts_.imem_words_ignored += ev.imem_ignored;\n"
         "    if (ev.imem_ignored)\n"
         "        bank_.apply_hw(ids::STATUS, ids::STATUS_HOST_WROTE_MASK, ids::STATUS_HOST_WROTE_MASK);\n")],
    "imem-word-clears-host-wrote (section 8)": [
        (C, "        ++counts_.imem_words_written;\n",
         "        ++counts_.imem_words_written;\n"
         "        bank_.apply_hw(ids::STATUS, 0, ids::STATUS_HOST_WROTE_MASK);\n")],

    # ---- reset, the closed form, the host's drive, the prediction ------------------------------
    "flops-not-reset (RST-01)": [
        (C, "        bus_ = bus_state{};\n", "")],
    "settle-ignores-mosi (contract 3)": [
        (H, "m1 == p.mosi && m2 == p.mosi &&", "")],
    "idle-edges-uncounted (contract 3)": [
        (C, "    edge_ += n;\n}", "}")],
    "output-edge-too-late (contract 3)": [
        (C, "((b.nbyte - 2u) & 3u) == 3 && b.bitcnt >= 6)", "((b.nbyte - 2u) & 3u) == 3 && b.bitcnt >= 7)")],
    "cpha0-first-bit-missing (SPIM-01)": [
        (C, "    if (!cpha) drive(first, p.sclk, bit(0)); // the first bit before the first edge\n", "")],
    "sample-cycle-late (SPIM-06)": [
        (C, "if (leading != cpha) out.samples.push_back(e - 1);",
         "if (leading != cpha) out.samples.push_back(e);")],
    "predict-skips-an-edge": [
        (C, "std::uint64_t until = driven ? no_cycle : drives[next].edge + 1;",
         "std::uint64_t until = driven ? no_cycle : drives[next].edge + 2;")],
    "predict-ignores-the-controls (RST-01)": [
        (C, "if (controls && controls->published(k - 1)) {", "if (false) {")],
    "predict-reads-the-next-cycle's-controls": [
        (C, "const ctrl_state c = controls->at(k - 1);", "const ctrl_state c = controls->at(k);")],
    "predict-reset-keeps-the-flops (RST-01)": [
        (C, "            s = bus_state{};\n            f = reset_file();\n", "            f = reset_file();\n")],
    "predict-reset-keeps-the-registers (RST-03)": [
        (C, "            s = bus_state{};\n            f = reset_file();\n", "            s = bus_state{};\n")],
    "predict-keeps-old-boot-hold (MEM-02)": [
        (C, "            hold = c.boot_hold;\n", "")],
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
    "miso-record-forgets-silently": [
        (C, "        miso_forgotten_ = true;\n", "")],
    "miso-record-misses-reset (RST-01)": [
        (C, "        valid_ = true;\n        record_miso();\n", "        valid_ = true;\n")],
    "miso-record-one-edge-late": [
        (C, "miso_.push_back({edge_, level});", "miso_.push_back({edge_ + 1, level});")],
    "predict-reports-faults": [
        (C, "        return r.peek_word(index);\n    }\n    std::uint32_t peek_word",
         "        return r.imem_word(index, 0);\n    }\n    std::uint32_t peek_word")],

    # ---- the views ------------------------------------------------------------------------------
    "answer-bit-order": [
        (V, "if (p.miso[b]) miso = std::uint8_t(miso | (0x80u >> b));",
         "if (p.miso[b]) miso = std::uint8_t(miso | (1u << b));")],
    "lt-clock-unchecked": [
        (V, "if (f.clock != period() || f.half == 0) {", "if (f.half == 0) {")],
    "lt-edge-unchecked": [
        (V, "    if (edge_time(first) != at) {", "    if (false) {")],
    "lt-select-edge-unchecked": [
        (V, "    if (edge_time(cycle_of(at)) != at) {", "    if (false) {")],
    "too-fast-accepted (SPIS-01)": [
        (V, "constexpr std::uint32_t min_half = 4;", "constexpr std::uint32_t min_half = 2;")],
    "lt-drive-one-edge-late": [
        (V, "const sc_time delay = edge_time(d.edge) - sc_time_stamp();",
         "const sc_time delay = edge_time(d.edge + 1) - sc_time_stamp();")],
    "lt-idle-not-recorded": [
        (V, "    record_idle(engine_);\n    deviation(provisional_id, provisional_text);\n"
            "    deviation(host_wrote_id, host_wrote_text);\n    SC_METHOD",
         "    deviation(provisional_id, provisional_text);\n"
         "    deviation(host_wrote_id, host_wrote_text);\n    SC_METHOD")],
    "level-not-at-select (SPIS-01)": [
        (V, "const sc_time when = at_select && eng().applied() <= cycle_of(select_at_) ? select_at_ : at;",
         "const sc_time when = at;")],
    "level-late-not-declared": [
        (V, "if (!at_select || eng().applied() > cycle_of(select_at_)) deviation(level_id, level_text);",
         "if (false) deviation(level_id, level_text);")],
    "lt-controls-not-given-to-the-answer (RST-01)": [
        (V, "s.drives, s.samples, controls());", "s.drives, s.samples, nullptr);")],
    "answer-not-kept": [
        (V, "    answers_.push_back(a);\n", "")],
    "mismatch-not-reported": [
        (V, "            engine_.report_fault(\n                fault_kind::model_fault, \"answer-mismatch\",",
         "            if (false) engine_.report_fault(\n                fault_kind::model_fault, \"answer-mismatch\",")],
    "mismatch-reported-for-each-bit": [
        (V, "a[i].cycle <= done && !wrong; ++i) {", "a[i].cycle <= done; ++i) {")],
    "mismatch-reported-again": [
        (V, "if (!wrong && i < a.size())", "if (i < a.size())")],
    "mismatch-in-the-wrong-cycle": [
        (V, "                a[i].cycle);\n", "                done);\n")],
    "last-sample-not-checked": [
        (V, "for (std::size_t i = 0; i < samples.size(); ++i) a.push_back",
         "for (std::size_t i = 0; i + 1 < samples.size(); ++i) a.push_back")],
    "answer-kept-only-when-checked-at-once": [
        (V, "            open.emplace_back(a.begin() + static_cast<std::ptrdiff_t>(i), a.end());\n",
         "            (void)0;\n")],
    "answer-at-start-not-declared": [
        (V, '    deviation("LT-SPI-SLAVE-ANSWER-AT-START",', '    if (false) deviation("LT-SPI-SLAVE-ANSWER-AT-START",')],
    "late-snap-not-declared": [
        (V, '        deviation("LT-SPI-SLAVE-LATE-SNAP",', '        if (false) deviation("LT-SPI-SLAVE-LATE-SNAP",')],
    "boot-word-no-wake (MEM-02)": [
        (V, "    for (const auto w : p.words) catch_up_.insert(w);\n", "")],
    "lt-provisional-label-missing": [
        (V, "    deviation(provisional_id, provisional_text);\n"
            "    deviation(host_wrote_id, host_wrote_text);\n    SC_METHOD",
         "    deviation(host_wrote_id, host_wrote_text);\n    SC_METHOD")],
    "lt-host-wrote-label-missing": [
        (V, "    deviation(host_wrote_id, host_wrote_text);\n    SC_METHOD",
         "    if (false) deviation(host_wrote_id, host_wrote_text);\n    SC_METHOD")],
    "ut-provisional-label-missing": [
        (V, "    deviation(provisional_id, provisional_text);\n"
            "    deviation(host_wrote_id, host_wrote_text);\n}",
         "    deviation(host_wrote_id, host_wrote_text);\n}")],
    "ut-host-wrote-label-missing": [
        (V, "    deviation(host_wrote_id, host_wrote_text);\n}",
         "    if (false) deviation(host_wrote_id, host_wrote_text);\n}")],
    "ut-in-call-not-declared": [
        (V, '    deviation("UT-SPI-SLAVE-IN-CALL",', '    if (false) deviation("UT-SPI-SLAVE-IN-CALL",')],
    "ut-select-deferral-not-declared": [
        (V, '        deviation("UT-SPI-SLAVE-SELECT-AT-FIRST-BYTE",',
         '        if (false) deviation("UT-SPI-SLAVE-SELECT-AT-FIRST-BYTE",')],
    "ut-byte-not-run-to-end": [
        (V, "    if (s.end + 3 > step())\n"
            "        record_device_input(in_port_sclk, sclk ? 1u : 0u, unsigned(s.end + 3 - step()));\n",
         "")],
    "ut-deselect-not-carried": [
        (V, "record_device_input(in_port_cs_n, 1, 3);", "record_device_input(in_port_cs_n, 1, 0);")],
    "ut-too-fast-run": [
        (V, "                             step());\n        return false;",
         "                             step());\n        return true;")],

    # ---- the boot port (MEM-02) -------------------------------------------------------------------
    "boot-index-dropped": [
        (V, "boot->write_word(std::uint8_t(index_), r.value, delay)", "boot->write_word(0, r.value, delay)")],
    "boot-delay-dropped": [
        (V, "boot->write_word(std::uint8_t(index_), r.value, delay)",
         "boot->write_word(std::uint8_t(index_), r.value, delay - delay)")],
    "boot-read-index-dropped": [
        (V, "if (!boot->read_word(index, word)) {", "if (!boot->read_word(0, word)) {")],

    # ---- parameters (C5) and statistics (C9) --------------------------------------------------
    "mailbox-words-accepted (C5)": [
        (V, "if (mailbox_words.get_value() != kalam::ip::spis::mailbox_words)",
         "if (mailbox_words.get_value() != kalam::ip::spis::mailbox_words && false)")],
    "host-write-loses-accepted (C5)": [
        (V, "if (!host_write_wins.get_value())", "if (!host_write_wins.get_value() && false)")],
    "sync-stages-accepted (C5)": [
        (V, "if (synchronizer_stages.get_value() != 2)", "if (synchronizer_stages.get_value() != 2 && false)")],
    "stats-swapped (C9)": [
        (V, r'<< ",\"selections\":" << c.selections', r'<< ",\"selections\":" << c.bytes_received')],
    "refusals-not-counted (C9)": [
        (V, "        ++refused_;\n", "")],
    "boot-writes-not-counted (C9)": [
        (V, "        ++writes_;\n", "")],
    "mismatches-not-counted (C9)": [
        (V, "            ++mismatches_;\n", "")],
    "settle-skips-the-checks": [
        ("ip/common/src/view.cpp", "    engine_.advance_to(cycle_of(t));\n    after_settle();\n",
         "    engine_.advance_to(cycle_of(t));\n")],
    "lt-settle-not-checked": [
        (V, "void lt::after_settle() { check_answers(); }", "void lt::after_settle() {}")],
    "lt-access-not-checked": [
        (V, "    lt_view_base::after_access();\n    check_answers();\n", "    lt_view_base::after_access();\n")],

    # ---- the SPI boot host test device --------------------------------------------------------
    "boot-host: starts off an edge": [
        (B, "if (timed() && to_edge() != 0) pass(to_edge());", "if (false) pass(to_edge());")],
    "boot-host: no setup": [
        (B, "        pass(setup_);\n", "")],
    "boot-host: no gap": [
        (B, "            if (k != 0) pass(gap_);\n", "")],
    "boot-host: no hold": [
        (B, "        pass(hold_);\n", "")],
    "boot-host: no idle": [
        (B, "        pass(idle_);\n", "")],
    "boot-host: byte time short": [
        (B, "pass(byte_);", "pass(byte_ / 16 * 15);")],
    "boot-host: frame without the clock": [
        (B, "f.clock = clock_;", "f.clock = clock_ * 2.0;")],
    "boot-host: frame half wrong (SPIS-01)": [
        (B, "f.half = half_;", "f.half = half_ + 1;")],
    "boot-host: byte time wraps in 32 bits": [
        (B, "16u * std::uint64_t(t.half)", "16u * t.half")],
    "boot-host: frame time apart from the wait": [
        (B, "f.duration = sc_core::sc_time::from_value(byte_);", "f.duration = clock_ * (16.0 * half_ + 1.0);")],
    "boot-host: durations unchecked": [
        (B, "if (p != 0 && clocks > last_tick / p)", "if (false)")],
    "boot-host: longest duration refused": [
        (B, "if (p != 0 && clocks > last_tick / p)", "if (p != 0 && clocks >= last_tick / p)")],
    "boot-host: setup unchecked": [
        (B, 'setup_(ticks("setup", t.setup))', "setup_(t.setup * clock.value())")],
    "boot-host: gap unchecked": [
        (B, 'gap_(ticks("gap", t.gap))', "gap_(t.gap * clock.value())")],
    "boot-host: hold unchecked": [
        (B, 'hold_(ticks("hold", t.hold))', "hold_(t.hold * clock.value())")],
    "boot-host: idle unchecked": [
        (B, 'idle_(ticks("idle", t.idle))', "idle_(t.idle * clock.value())")],
    "boot-host: end of time unchecked": [
        (B, "        check_end(out.size());\n", "")],
    "boot-host: end of time checked after the select": [
        (B, "        check_end(out.size());\n        align();\n        spi->chip_select(true, sc_core::SC_ZERO_TIME);\n",
         "        align();\n        spi->chip_select(true, sc_core::SC_ZERO_TIME);\n        check_end(out.size());\n")],
    "boot-host: end of time without the alignment": [
        (B, "        take(to_edge(), 1);\n", "")],
    "boot-host: end of time without the setup": [
        (B, "        take(setup_, 1);\n", "")],
    "boot-host: end of time without the bytes": [
        (B, "        take(byte_, bytes);\n", "        take(byte_, bytes - 1);\n")],
    "boot-host: end of time without the gaps": [
        (B, "        take(gap_, bytes == 0 ? 0 : bytes - 1);\n", "")],
    "boot-host: end of time with a gap too many": [
        (B, "        take(gap_, bytes == 0 ? 0 : bytes - 1);\n", "        take(gap_, bytes);\n")],
    "boot-host: end of time without the hold": [
        (B, "        take(hold_, 1);\n", "")],
    "boot-host: end of time without the idle": [
        (B, "        take(idle_, 1);\n", "")],
    "boot-host: command words msb first": [
        (B, "out.push_back(std::uint8_t(w >> (8 * b)));", "out.push_back(std::uint8_t(w >> (24 - 8 * b)));")],
    "boot-host: image words msb first": [
        (B, "words[i / 4] |= std::uint32_t(image[i]) << (8 * (i % 4));",
         "words[i / 4] |= std::uint32_t(image[i]) << (24 - 8 * (i % 4));")],
    "boot-host: read words msb first": [
        (B, "r[i / 4] |= std::uint32_t(in[3 + i]) << (8 * (i % 4));",
         "r[i / 4] |= std::uint32_t(in[3 + i]) << (24 - 8 * (i % 4));")],
    "boot-host: partial word dropped": [
        (B, "words((image.size() + 3) / 4, 0);", "words(image.size() / 4, 0);"),
        (B, "for (std::size_t i = 0; i < image.size(); ++i)",
         "for (std::size_t i = 0; i < image.size() / 4 * 4; ++i)")],
    "boot-host: no dummy byte (BOOT-05)": [
        (B, "std::vector<std::uint8_t> out{cmd, index, 0};\n        out.resize(3 + 4 * words, 0);",
         "std::vector<std::uint8_t> out{cmd, index};\n        out.resize(2 + 4 * words, 0);"),
        (B, "std::uint32_t(in[3 + i])", "std::uint32_t(in[2 + i])")],
    "boot-host: data read from the dummy byte": [
        (B, "std::uint32_t(in[3 + i])", "std::uint32_t(in[2 + i])")],
    "boot-host: id bytes shifted": [
        (B, "return {in[2], in[3], in[4], in[5]};", "return {in[1], in[2], in[3], in[4]};")],
    "boot-host: id unchecked": [
        (B, "if (r.id_ok && !image.empty()) {", "if (!image.empty()) {")],
    "boot-host: size unchecked (BOOT-03)": [
        (B, "if (image.size() > imem_bytes) {", "if (image.size() > imem_bytes && false) {")],
    "boot-host: size off by one (D1)": [
        (B, "if (image.size() > imem_bytes) {", "if (image.size() >= imem_bytes) {")],
    "boot-host: load in the set mode": [
        (B, "        set_mode(0);\n        r.id_ok", "        r.id_ok")],
    "boot-host: mode not restored": [
        (B, "        cpol_ = cpol;\n        cpha_ = cpha;\n        return r;",
         "        cpol_ = cpol && false;\n        cpha_ = cpha && false;\n        return r;")],
    "boot-host: cpol and cpha swapped": [
        (B, "cpol_ = (mode & 2u) != 0;\n        cpha_ = (mode & 1u) != 0;",
         "cpol_ = (mode & 1u) != 0;\n        cpha_ = (mode & 2u) != 0;")],
    "boot-host: read-back not compared (BOOT-04)": [
        (B, "if (back[k] != words[k]) ++r.mismatches;", "if (back[k] != words[k] && false) ++r.mismatches;")],
    "boot-host: read-back from word 1": [
        (B, "const auto back = read_imem(0, words.size());", "const auto back = read_imem(1, words.size());")],
    "boot-host: mailbox written as imem": [
        (B, "transaction(with_words(write_mbox_cmd, reg, words));",
         "transaction(with_words(write_imem_cmd, reg, words));")],
    "boot-host: transactions not counted": [
        (B, "        ++transactions_;\n", "")],
    "boot-host: bytes not counted": [
        (B, "        bytes_ += out.size();\n", "")],
    "boot-host: words not counted": [
        (B, "            words_loaded_ += words.size();\n", "")],
    "boot-host: mismatches not counted": [
        (B, "                mismatches_ += r.mismatches;\n", "")],
}

if __name__ == "__main__":
    mutate.main(MUTANTS)
