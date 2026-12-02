#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : memory_mutations.py
# Created     : 2026-11-26
# Description : Planted faults in boot and memory integration.
# =============================================================================
"""Isolated boot/lifecycle faults must compile and fail actual memory integration."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from ip_mutations import compile_consumer, replace
from run_memory_checks import ROOT

LOADER = 'platform/include/kalam/platform/backdoor_loader.hpp'
PLATFORM = 'platform/include/kalam/platform/memory_platform.hpp'
MUTATIONS = (
    ('omit_boot_barrier', 'cpu/include/kalam/cpu/views.hpp', 'lt16',
     'if (services_.cycle_barrier(cycle)) synchronize();', '(void)cycle;'),
    ('wrong_boot_phase', LOADER, 'lt16', 'static constexpr std::uint64_t load_cycle = 3;',
     'static constexpr std::uint64_t load_cycle = 2;'),
    ('wrong_word_lane', LOADER, 'lt16', 'word.value >> (8 * i)', 'word.value >> (8 * (3 - i))'),
    ('accept_overlap', LOADER, 'validation', '(i && words[i - 1].byte_address == address)', 'false'),
    ('ignore_short_write', LOADER, 'short', 'transferred != 4 ||', '(transferred != 4 && false) ||'),
    ('ignore_window', LOADER, 'wrong_window',
     '!previous.rst_n || !current.rst_n || !previous.boot_hold || !current.boot_hold || current.retire',
     'previous.retire || current.retire'),
    ('ignore_profile_mismatch', PLATFORM, 'param_mismatch',
     'dmem_bytes.get_value() != regs::generated::dmem_bytes',
     'dmem_bytes.get_value() != regs::generated::dmem_bytes && false'),
    ('ignore_typed_failure', LOADER, 'typed', 'tx.status.result != kalam::access_status::category::ok ||',
     '(tx.status.result != kalam::access_status::category::ok && false) ||'),
    ('ignore_standard_failure', LOADER, 'status',
     '(gp.get_response_status() != tlm::TLM_OK_RESPONSE && gp.get_response_status() != tlm::TLM_INCOMPLETE_RESPONSE)',
     '(gp.get_response_status() != tlm::TLM_INCOMPLETE_RESPONSE && false)'),
    ('ignore_time_advance', LOADER, 'timed', 'sc_core::sc_time_stamp() != now)',
     '(sc_core::sc_time_stamp() != now && false))'),
    ('stage_after_elaboration', LOADER, 'missing', 'domain_.frozen() || staged_', 'staged_'),
    ('wrong_dmem_array_size', PLATFORM, 'lt16',
     'domain.period(), dmem_bytes.get_value()', 'domain.period(), imem_bytes.get_value()'),
    ('ignore_imem_profile', PLATFORM, 'imem_mismatch',
     'imem_bytes.get_value() != regs::generated::imem_bytes',
     '(imem_bytes.get_value() != regs::generated::imem_bytes && false)'),
    ('ignore_clock_profile', PLATFORM, 'late_clock',
     'clock_hz.get_value() != regs::generated::clock_hz',
     '(clock_hz.get_value() != regs::generated::clock_hz && false)'),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='kalam-memory-mutants-') as tmp:
        for name, relative, case, before, after in MUTATIONS:
            overlay = Path(tmp) / name
            replace(ROOT / relative, overlay / relative, before, after)
            binary = compile_consumer(args.build_dir.resolve(), 'tests/platform/memory/main.cpp', 'kalam_memory_test', overlay,
                                      includes=(overlay / 'platform/include', overlay / 'cpu/include'))
            result = subprocess.run([str(binary), case], capture_output=True, text=True)
            output = result.stdout + result.stderr
            assert result.returncode == 1 and 'PLATFORM_MEMORY_ASSERT:' in output and 'PLATFORM_MEMORY_PASS' not in output, (name, result.returncode, output)
            print('PLATFORM_MEMORY_MUTATION_CAUGHT', name, output.strip().splitlines()[-1], flush=True)
    print('PLATFORM_MEMORY_MUTATIONS_PASS 14', flush=True)


if __name__ == '__main__':
    main()
