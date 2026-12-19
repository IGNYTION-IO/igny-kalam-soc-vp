#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-26
# Description : Plant one fault at a time in fw/ and require the checks to fail.
# =============================================================================
"""Plant one fault at a time in a scratch copy of fw/ and require tests/fw/run_checks.py to fail.

Run with the managed Python:  python3 -I -B tests/fw/mutations.py --scratch <empty dir>
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
CHECKS = ROOT / 'tests/fw/run_checks.py'

# (name, file, before, after, marker) or (name, [(file, before, after), ...], marker); the marker is
# text the failing check must print.
MUTATIONS = [
    ('drop_rodata_assert', 'link.ld',
     'ASSERT(SIZEOF(.rodata) == 0,', 'ASSERT(1,', 'string_literal: build succeeded'),
    ('drop_data_assert', 'link.ld',
     'ASSERT(SIZEOF(.data) == 0,', 'ASSERT(1,', 'initialised_global: build succeeded'),
    ('drop_imem_size_rule', 'link.ld',
     'ASSERT(__kalam_imem_bytes == 256 ||', 'ASSERT(1 ||', 'imem_2048_illegal: build succeeded'),
    ('drop_dmem_size_rule', 'link.ld',
     'ASSERT(__kalam_dmem_bytes >= 256 &&', 'ASSERT(1 ||', 'dmem_384_illegal: build succeeded'),
    ('drop_stack_reserve', 'link.ld',
     'ASSERT(__stack_top - __bss_end >= __kalam_stack_reserve,', 'ASSERT(1,', 'stack_reserve: build succeeded'),
    ('stack_top_below_dmem_end', 'link.ld',
     '__stack_top = ORIGIN(DMEM) + LENGTH(DMEM);', '__stack_top = ORIGIN(DMEM) + LENGTH(DMEM) - 16;',
     '__stack_top is not the top of DMEM'),
    # crt0.o normally links first, so _start would land at 0 even without the KEEP line; these
    # mutants also link the demo first, which only the KEEP line, the ASSERT and the checks catch.
    ('start_after_main', [
        ('link.ld', '    KEEP(*(.text.init))\n', ''),
        ('Makefile', '$(BUILD)/crt0.o $(BUILD)/demos/$*.o -lgcc', '$(BUILD)/demos/$*.o $(BUILD)/crt0.o -lgcc')],
     'build A: build failed'),
    ('start_after_main_no_assert', [
        ('link.ld', '    KEEP(*(.text.init))\n', ''),
        ('link.ld', 'ASSERT(_start == ORIGIN(IMEM),', 'ASSERT(1,'),
        ('Makefile', '$(BUILD)/crt0.o $(BUILD)/demos/$*.o -lgcc', '$(BUILD)/demos/$*.o $(BUILD)/crt0.o -lgcc')],
     'is not the reset vector (MAP-04)'),
    ('hand_typed_imem_size', 'layout.ld.in',
     'KALAM_LD __kalam_imem_bytes IMEM_BYTES', 'KALAM_LD __kalam_imem_bytes 0x00000400u',
     'imem_256_variant_overflow: build succeeded'),
    ('crt0_wrong_stack', 'crt0.S',
     'addi    sp, sp, %lo(__stack_top)', 'addi    sp, sp, %lo(__stack_top) - 4',
     'crt0 sets sp to 0x100000fc'),
    ('crt0_writes_putc', 'crt0.S',
     'sw      a0, %lo(__kalam_sim_exit)(t0)', 'sw      a0, %lo(__kalam_sim_exit - 4)(t0)',
     'crt0 writes 0x20000f00'),
    ('crt0_exit_drops_a0', 'crt0.S',
     'sw      a0, %lo(__kalam_sim_exit)(t0)', 'sw      zero, %lo(__kalam_sim_exit)(t0)',
     "EXIT must store main's return value"),
    # The dense switch in week1_arith becomes a table too, so the demos' own build stops first.
    ('allow_jump_tables', 'Makefile',
     '-fno-builtin -fno-jump-tables -fno-tree-switch-conversion', '-fno-builtin -fno-tree-switch-conversion',
     'build A: build failed'),
    ('allow_switch_tables', 'Makefile',
     '-fno-builtin -fno-jump-tables -fno-tree-switch-conversion', '-fno-builtin -fno-jump-tables',
     'switch_value_table: build failed'),
    ('allow_m_extension', 'Makefile',
     'ARCH := -march=rv32i ', 'ARCH := -march=rv32im ', 'arch attribute is not plain rv32i'),
    ('allow_compressed', 'Makefile',
     'ARCH := -march=rv32i ', 'ARCH := -march=rv32ic ', 'ELF flags are not plain ilp32 without RVC'),
    ('allow_orphan_sections', 'Makefile',
     ' -Wl,--orphan-handling=error', '', 'orphan_section: build succeeded'),
    ('stamp_omits_tools_path', 'Makefile',
     'BUILD_OPTIONS := cc=$(CC) id=', 'BUILD_OPTIONS := id=', 'reuse_tools: crt0.o was not rebuilt'),
    ('stamp_omits_link_flags', 'Makefile',
     ' ldflags=$(LDFLAGS)\n', '\n', 'reuse_stack_reserve: build succeeded'),
    ('objects_ignore_stamp', 'Makefile',
     '$(BUILD)/demos/%.o: demos/%.c Makefile $(STAMP)', '$(BUILD)/demos/%.o: demos/%.c Makefile',
     'reuse_flags: EXTRA_CFLAGS=-g in a reused build directory gave no debug information'),
    ('stamp_always_rewritten', 'Makefile',
     'ifneq ($(file < $(STAMP)),$(BUILD_OPTIONS))', 'ifneq (1,0)',
     'reuse_unchanged: an identical second build rebuilt something'),
    ('accept_any_gcc', 'Makefile',
     'ifneq ($(GCC_ID),14.2.0 riscv-none-elf)', 'ifneq (14.2.0 riscv-none-elf,14.2.0 riscv-none-elf)', 'foreign_gcc: refused without the expected message'),
    ('accept_any_make', 'Makefile',
     'ifneq ($(MAKE_VERSION),4.4.1)', 'ifneq (4.4.1,4.4.1)', 'foreign_make: build succeeded'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--scratch', type=Path, required=True, help='empty or absent scratch directory')
    args = parser.parse_args()
    scratch = args.scratch.resolve()
    if scratch.exists() and any(scratch.iterdir()):
        raise SystemExit(f'{scratch} is not empty')
    scratch.mkdir(parents=True, exist_ok=True)
    missed = []
    for mutation in MUTATIONS:
        name, edits, marker = (mutation[0], [mutation[1:4]], mutation[4]) if len(mutation) == 5 else mutation
        tree = scratch / name / 'fw'
        shutil.copytree(ROOT / 'fw', tree, ignore=shutil.ignore_patterns('build'))
        for filename, before, after in edits:
            target = tree / filename
            text = target.read_text()
            if text.count(before) != 1:
                raise SystemExit(f'{name}: mutation anchor drifted in {filename}')
            target.write_text(text.replace(before, after))
        result = subprocess.run([sys.executable, '-I', '-B', str(CHECKS), '--fw', str(tree),
                                 '--build-dir', str(scratch / name / 'checks')], text=True, capture_output=True)
        output = result.stdout + result.stderr
        failure = [line for line in output.splitlines() if line.startswith('FW_CHECK_FAILED')]
        if result.returncode == 1 and failure and marker in failure[0] and 'FW_CHECKS_PASS' not in output:
            print(f'FW_MUTATION_CAUGHT {name}: {failure[0][len("FW_CHECK_FAILED "):].splitlines()[0][:120]}',
                  flush=True)
        else:
            missed.append(name)
            print(f'FW_MUTATION_MISSED {name} (exit {result.returncode})\n{output[-2000:]}', flush=True)
    if missed:
        raise SystemExit(f'missed mutations: {", ".join(missed)}')
    print(f'FW_MUTATIONS_PASS {len(MUTATIONS)}', flush=True)


if __name__ == '__main__':
    main()
