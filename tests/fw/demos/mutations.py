#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-12-11
# Description : Plant one fault at a time in the demos or their script; the demo checks must fail.
# =============================================================================
"""Plant one fault at a time and require tests/fw/demos/run_checks.py to fail on it with an assertion.

A fault is planted in a scratch copy of fw/ (the firmware), of the checks themselves (the press
script) or of the correct student adder (checked through --week1-split), never in the real tree. The
adder's fault builds a second simulator, next to the one given, in the scratch directory.

Run with the managed Python, after building the simulator:
    python3 -I -B tests/fw/demos/mutations.py --simulator <build>/vp/kalam-vp-sim --scratch <empty dir>
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
CHECKS = ROOT / 'tests/fw/demos/run_checks.py'
STUDENT_ADDER = ROOT / 'tests/core_blocks/student/adder.sv'

# (name, where, file, before, after, demo, marker): where is 'fw' (a file of the firmware tree),
# 'checks' (run_checks.py) or 'adder' (the student adder, run with --week1-split); demo is the --only
# selection; marker is text the failure must contain.
MUTATIONS = [
    ('press_dropped_from_script', 'checks', 'run_checks.py',
     '(61_000, UP), ', '', 'button_counter', 'button_counter_lt: count lines'),
    ('registers_wrong_expected_value', 'fw', 'demos/registers.c',
     'GPIO_OUT, 0xf3u);', 'GPIO_OUT, 0xf4u);', 'registers', 'registers_ut: expected PASS exit=0'),
    ('week1_arith_wrong_expected_sum', 'fw', 'demos/week1_arith.c',
     'add_check(0x7fffffffu, 0x00000001u, 0x80000000u);', 'add_check(0x7fffffffu, 0x00000001u, 0x80000001u);',
     'week1_arith', 'week1_arith_ut: expected PASS exit=0'),
    # The last check is not run: main still returns 0, so only the console lines show it.
    ('week1_arith_skips_the_last_check', 'fw', 'demos/week1_arith.c',
     '    branch_check(BR_BGEU, 0x7fffffffu, 0x80000000u, 0u);', '', 'week1_arith', 'week1_arith_ut: console'),
    ('button_counter_counts_levels', 'fw', 'demos/button_counter.c',
     'uint32_t pressed = now & ~before;', 'uint32_t pressed = now;', 'button_counter',
     'button_counter_lt: count lines'),
    # Takes the first read of IN as the baseline: a button held from the start is never a rising edge.
    ('button_counter_misses_a_press_held_from_start', 'fw', 'demos/button_counter.c',
     '    uint32_t before = 0;', '    uint32_t before = GPIO_IN;', 'button_counter',
     'button_counter_lt_up_from_start: count lines'),
    # Reads IN every 12 000 cycles or more: every 20 000-cycle press is still seen, 5 000-cycle ones are not.
    ('button_counter_reads_in_slowly', 'fw', 'demos/button_counter.c',
     '        uint32_t now = GPIO_IN;\n',
     '        for (uint32_t start = CNT_CYCLE_LO; CNT_CYCLE_LO - start < 12000u;) {\n        }\n'
     '        uint32_t now = GPIO_IN;\n', 'button_counter', 'button_counter_lt_hold_5000'),
    ('toggle_stops_short_on_the_way_down', 'fw', 'demos/toggle.c',
     'for (uint32_t i = 7u; i-- > 0;)', 'for (uint32_t i = 6u; i-- > 0;)', 'toggle', 'toggle_ut: pins'),
    ('toggle_waits_half_a_step', 'fw', 'demos/toggle.c',
     '< (uint32_t)(STEP_CYCLES)', '< (uint32_t)(STEP_CYCLES) / 2u', 'toggle', 'toggle_ut: steps are not'),
    # docs/WEEK1_LAB.md, part 6: cout becomes the signed overflow. Only the split wrapper can see it.
    ('split_adder_cout_is_overflow', 'adder', 'adder.sv',
     'assign cout = carry[W];', 'assign cout = carry[W] ^ carry[W-1];', 'week1_split',
     "week1_split_shadow_ut: expected PASS exit=0 as the last line, got exit 5: 'kalam-vp: SHADOW alu_adder.sum_o"),
]


def plant(text, before, after, name):
    if text.count(before) != 1:
        raise SystemExit(f'{name}: mutation anchor drifted ({text.count(before)} matches)')
    return text.replace(before, after)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    where = parser.add_mutually_exclusive_group(required=True)
    where.add_argument('--simulator', type=Path, help='the kalam-vp-sim executable to run')
    where.add_argument('--build', type=Path, help='configured project build directory')
    parser.add_argument('--scratch', type=Path, required=True, help='empty or absent scratch directory')
    parser.add_argument('--vp-root', type=Path, default=ROOT, help='tree holding vp/kalam_vp.py (default: this one)')
    args = parser.parse_args()
    scratch = args.scratch.resolve()
    if scratch.exists() and any(scratch.iterdir()):
        raise SystemExit(f'{scratch} is not empty')
    scratch.mkdir(parents=True, exist_ok=True)
    target = ['--simulator', str(args.simulator.resolve())] if args.simulator else ['--build', str(args.build.resolve())]
    like = args.build.resolve() if args.build else args.simulator.resolve().parents[1]

    missed = []
    for name, where, filename, before, after, demo, marker in MUTATIONS:
        work = scratch / name
        checks, fw = CHECKS, ROOT / 'fw'
        selection = [*target, '--only', demo]
        if where == 'adder':
            adder = work / filename
            work.mkdir()
            adder.write_text(plant(STUDENT_ADDER.read_text(), before, after, name))
            selection = ['--week1-split', str(work / 'build'), '--like', str(like), '--adder', str(adder)]
        elif where == 'fw':
            fw = work / 'fw'
            shutil.copytree(ROOT / 'fw', fw, ignore=shutil.ignore_patterns('build'))
            (fw / filename).write_text(plant((fw / filename).read_text(), before, after, name))
        else:
            work.mkdir()
            checks = work / filename
            checks.write_text(plant(CHECKS.read_text(), before, after, name))
        result = subprocess.run([sys.executable, '-I', '-B', str(checks), '--fw', str(fw),
                                 '--vp-root', str(args.vp_root.resolve()), *selection,
                                 '--scratch', str(work / 'checks')], capture_output=True, text=True)
        output = result.stdout + result.stderr
        failure = [line for line in output.splitlines() if line.startswith('FW_DEMO_CHECK_FAILED ')]
        if result.returncode == 1 and failure and marker in failure[0] and 'FW_DEMO_CHECKS_PASS' not in output:
            print(f'FW_DEMO_MUTATION_CAUGHT {name}: {failure[0][len("FW_DEMO_CHECK_FAILED "):][:160]}', flush=True)
        else:
            missed.append(name)
            print(f'FW_DEMO_MUTATION_MISSED {name} (exit {result.returncode})\n{output[-3000:]}', flush=True)
    if missed:
        raise SystemExit(f'missed mutations: {", ".join(missed)}')
    print(f'FW_DEMO_MUTATIONS_PASS {len(MUTATIONS)}', flush=True)


if __name__ == '__main__':
    main()
