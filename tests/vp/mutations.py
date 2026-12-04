#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-12-02
# Description : Plant one fault at a time in a copy of the runner and require its checks to fail.
# =============================================================================
"""Plant one fault at a time in a scratch copy of vp/ and configs/; tests/vp/run_checks.py must fail.

Run with the managed Python:
    python3 -I -B tests/vp/mutations.py --build <configured build dir> --scratch <empty dir>
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
CHECKS = ROOT / 'tests/vp/run_checks.py'

# (name, file, before, after, marker): the marker is text the failing check must print.
MUTATIONS = [
    ('loader_accepts_dmem_data', 'vp/elf_image.py',
     '            if p_filesz:\n', '            if False:\n', 'elf_initialised_dmem'),
    ('loader_ignores_entry', 'vp/elf_image.py',
     '    if e_entry != imem.base:\n', '    if False:\n', 'elf_entry_not_reset_vector'),
    ('loader_ignores_flags', 'vp/elf_image.py', '    if e_flags != 0:\n', '    if False:\n', 'elf_compressed'),
    ('loader_ignores_overlap', 'vp/elf_image.py',
     '            if p_paddr < other_end and other_start < p_paddr + p_memsz:\n', '            if False:\n',
     'elf_overlapping'),
    ('loader_ignores_run_address', 'vp/elf_image.py',
     '        if p_vaddr != p_paddr:\n', '        if False:\n', 'elf_load_differs_from_run'),
    ('loader_imem_end_off_by_one_word', 'vp/elf_image.py',
     'return self.base <= start and start + length <= self.end',
     'return self.base <= start and start + length <= self.end + 4', 'elf_past_imem_end'),
    ('loader_big_endian_words', 'vp/elf_image.py',
     '(byte << (8 * (address - aligned)))', '(byte << (8 * (3 - (address - aligned))))',
     'loader words for blink differ'),
    ('loader_skips_empty_segments_unchecked', 'vp/elf_image.py',
     '        if p_type != PT_LOAD:\n            continue\n',
     '        if p_type != PT_LOAD or p_memsz == 0:\n            continue\n', 'elf_file_bytes_without_memory'),
    ('loader_refuses_empty_segments', 'vp/elf_image.py',
     '            continue  # occupies no memory', "            _refuse('empty')  # occupies no memory",
     'empty_segment_accepted'),
    ('launch_error_escapes', 'vp/kalam_vp.py',
     "    except OSError as error:\n        raise SimulatorFailed(f'cannot start",
     "    except ValueError as error:\n        raise SimulatorFailed(f'cannot start", 'cmake_cannot_start'),
    ('simulator_path_searched_on_path', 'vp/kalam_vp.py',
     '        return args.simulator.resolve()\n', '        return args.simulator\n', 'relative_simulator'),
    ('platform_refusal_reported_as_error', 'vp/kalam_vp.py',
     '        if process.returncode == SIMULATOR_REFUSED:\n', '        if False:\n', 'platform_simctl_level'),
    ('views_accept_any_block', 'vp/kalam_vp.py',
     '        elif block not in VIEW_BLOCKS:\n', '        elif False:\n', 'view_other_block'),
    ('views_accept_any_value', 'vp/kalam_vp.py',
     '        elif value not in VIEWS:\n', '        elif False:\n', 'view_bad_view'),
    ('views_not_passed_to_simulator', 'vp/kalam_vp.py',
     "            command += ['--set', VIEW_PARAMETER.format(block), json.dumps(view)]\n", '            pass\n',
     'views_passed'),
    ('views_not_verified', 'vp/kalam_vp.py', '    if wrong:\n        raise SimulatorFailed', '    if False:\n        raise SimulatorFailed',
     'view_not_applied'),
    ('views_not_shown', 'vp/kalam_vp.py', '    if shown:\n', '    if False:\n', 'views_passed'),
    ('shadow_reported_as_error', 'vp/kalam_vp.py', '    if mismatch:\n        print', '    if False:\n        print',
     'shadow_code_first'),
    ('shadow_detail_not_extracted', 'vp/kalam_vp.py', "SHADOW {mismatch[1]} {where}", "SHADOW {detail} {where}",
     'shadow_code_first'),
    ('shadow_code_found_anywhere', 'vp/kalam_vp.py', 'SHADOW_MISMATCH.fullmatch(detail)', 'SHADOW_MISMATCH.search(detail)',
     'shadow_code_elsewhere_not_first'),
    ('shadow_code_substring', 'vp/kalam_vp.py', 'SHADOW_MISMATCH.fullmatch(detail)',
     "SHADOW_MISMATCH.fullmatch(detail) or re.search('()SHADOW_MISMATCH', detail)",
     'shadow_code_elsewhere_path_model'),
    ('view_quotes_stripped_greedily', 'vp/kalam_vp.py', '            value = value[1:-1]\n',
     "            value = value[1:-1]\n        value = value.strip('\"\\'')\n", 'view_unmatched_quote'),
    ('view_quotes_not_paired', 'vp/kalam_vp.py', 'value[0] == value[-1] and value[0] in',
     'value[-1] in \'"\\\'\' and value[0] in', 'view_mismatched_quotes'),
    ('halt_reported_as_error', 'vp/kalam_vp.py', "    if completion == 'halted':\n", '    if False:\n',
     'halt_model: expected exit 6'),
    ('halt_cause_not_checked', 'vp/kalam_vp.py', '        if cause not in HALT_CAUSES:\n', '        if False:\n',
     'halt_unknown_cause'),
    ('number_checked_by_isdigit', 'vp/kalam_vp.py', 'not DECIMAL.fullmatch(text)', 'not text.isdigit()',
     'halt_pc_not_ascii_decimal'),
    ('number_length_not_bounded', 'vp/kalam_vp.py', ' or len(text) > len(str(2 ** bits - 1))\n', '\n',
     'halt_pc_4301_digits'),
    ('number_range_not_checked', 'vp/kalam_vp.py', '            or int(text) >= 2 ** bits):',
     '            or False):', 'halt_pc_too_large'),
    ('number_range_off_by_one', 'vp/kalam_vp.py', 'int(text) >= 2 ** bits', 'int(text) > 2 ** bits',
     'halt_pc_too_large'),
    ('halt_pc_width_64', 'vp/kalam_vp.py', "unsigned(result, 'halt_pc', 32)", "unsigned(result, 'halt_pc', 64)",
     'halt_pc_too_large'),
    ('halt_instret_not_checked', 'vp/kalam_vp.py', "unsigned(result, 'instret', 64)", "result.get('instret', '?')",
     'halt_instret_missing'),
    ('exit_value_not_checked', 'vp/kalam_vp.py', "unsigned(result, 'exit_value', 64)", "int(result['exit_value'])",
     'exit_value_missing'),
    ('halt_pc_not_eight_digits', 'vp/kalam_vp.py', 'pc=0x{pc:08x}', 'pc=0x{pc:x}', 'halt_model'),
    ('budget_reported_as_success', 'vp/kalam_vp.py',
     '        return BUDGET\n', '        return SUCCESS\n', 'budget_lt: expected exit 3'),
    ('exit_value_ignored', 'vp/kalam_vp.py',
     '        if value == 0:\n', '        if True:\n', 'firmware_failure: expected exit 1'),
    ('model_error_reported_as_firmware_failure', 'vp/kalam_vp.py',
     ' {where}\', flush=True)\n    return SIMULATOR_FAILED\n', ' {where}\', flush=True)\n    return FIRMWARE_FAILED\n',
     'model_error: expected exit 4'),
    ('budget_not_passed_to_simulator', 'vp/kalam_vp.py',
     "'--budget', str(args.max_cycles)", "'--budget', str(DEFAULT_MAX_CYCLES)", 'budget_lt'),
    ('levels_assumed_not_reported', 'vp/kalam_vp.py',
     "for name, level in sorted(rungs.items())) or 'none reported'",
     "for name, level in sorted({'soc.cpu0': rung}.items()))", 'are not every component'),
    ('preset_accepts_any_quantum', 'vp/kalam_vp.py',
     'if quantum is not None and (type(quantum) is not int or quantum != 1):', 'if False:',
     'preset_quantum_16'),
    ('preset_accepts_unknown_keys', 'vp/kalam_vp.py',
     '    if unknown:\n        raise Refused', '    if False:\n        raise Refused', 'preset_unknown_key'),
    ('preset_accepts_paths', 'vp/kalam_vp.py',
     "PRESET_NAME = re.compile(r'[a-z][a-z0-9-]*')", "PRESET_NAME = re.compile(r'.+')", 'unknown_preset'),
    ('ut_counts_called_cycles', 'vp/kalam_vp.py',
     '"steps" if rung == "ut" else "cycles"', '"cycles"', 'UT counts must be named steps'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--build', type=Path, required=True, help='configured project build directory')
    parser.add_argument('--scratch', type=Path, required=True, help='empty or absent scratch directory')
    args = parser.parse_args()
    scratch = args.scratch.resolve()
    if scratch.exists() and any(scratch.iterdir()):
        raise SystemExit(f'{scratch} is not empty')
    scratch.mkdir(parents=True, exist_ok=True)
    missed = []
    for name, filename, before, after, marker in MUTATIONS:
        tree = scratch / name / 'tree'
        for part in ('vp', 'configs'):
            shutil.copytree(ROOT / part, tree / part, ignore=shutil.ignore_patterns('__pycache__'))
        (tree / 'spec').mkdir()
        shutil.copy2(ROOT / 'spec/regmap.yaml', tree / 'spec/regmap.yaml')
        target = tree / filename
        text = target.read_text()
        if text.count(before) != 1:
            raise SystemExit(f'{name}: mutation anchor drifted in {filename}')
        target.write_text(text.replace(before, after))
        result = subprocess.run([sys.executable, '-I', '-B', str(CHECKS), '--build', str(args.build),
                                 '--scratch', str(scratch / name / 'checks'), '--vp-root', str(tree)],
                                text=True, capture_output=True)
        output = result.stdout + result.stderr
        failure = [line for line in output.splitlines() if line.startswith('VP_CHECK_FAILED')]
        if result.returncode == 1 and failure and marker in output and 'VP_CHECKS_PASS' not in output:
            print(f'VP_MUTATION_CAUGHT {name}: {failure[0][len("VP_CHECK_FAILED "):][:110]}', flush=True)
        else:
            missed.append(name)
            print(f'VP_MUTATION_MISSED {name} (exit {result.returncode})\n{output[-2000:]}', flush=True)
    if missed:
        raise SystemExit(f'missed mutations: {", ".join(missed)}')
    print(f'VP_MUTATIONS_PASS {len(MUTATIONS)}', flush=True)


if __name__ == '__main__':
    main()
