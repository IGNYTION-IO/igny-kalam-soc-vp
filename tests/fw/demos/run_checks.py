#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_checks.py
# Created     : 2026-12-11
# Description : Run the toggle, button_counter, registers and week1_arith demos on the virtual prototype.
#               With --week1-split, run week1_arith on the Week 1 lab's split adder.
# =============================================================================
"""Run the toggle, button_counter, registers and week1_arith demos on the virtual prototype and check them.

- registers passes at ut and lt and prints its eleven step lines exactly, with the board off and
  with it on (--pins), where it also shows its OE and OUT writes on the pins;
- week1_arith passes at ut and lt and prints ok for each of its 22 checks;
- with --week1-split, week1_arith also passes on the Week 1 lab's split adder wrapper with a correct
  adder (docs/WEEK1_LAB.md, part 6), in shadow and in rtl view, with the model's counts. This needs
  a second build of the simulator, made in the directory that --week1-split names;
- toggle, built with short delays, gives the expected --pins sequence, each step at least
  STEP_CYCLES after the one before;
- button_counter, driven by --press scripts, prints the exact count= lines, shows each count on its
  LEDs, applies every press, and ends with EXIT 0 through its "done" button. One script uses the
  default 20 000-cycle hold, one a 5 000-cycle hold (the firmware reads IN more often than that),
  and one runs at ut. Buttons held from cycle 0, before the firmware first reads IN, count once.

Every run is scripted and batch: no --interactive and no --speed, so wall-clock pacing never
decides a verdict.

Run with the managed Python, after building the simulator (docs/GETTING_STARTED.md):
    python3 -I -B tests/fw/demos/run_checks.py --simulator <build>/vp/kalam-vp-sim [--scratch <empty dir>]
    python3 -I -B tests/fw/demos/run_checks.py --week1-split <new or earlier dir> --like <build>
Without --scratch the firmware is built in a temporary directory, removed at the end.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
HOME = Path.home()
MAKE = HOME / 'Crucible/tools/make/4.4.1/tool_bin/make'

GPIO_LINE = re.compile(r'kalam-vp: gpio cycle=([0-9]+) out=0x([0-9a-f]{2}) oe=0x([0-9a-f]{2})')
PRESS_LINE = re.compile(r'kalam-vp: press cycle=([0-9]+) pin=([0-7])')
INPUTS_LINE = re.compile(r'inputs=(.*)')

# registers: one line per step (fw/demos/registers.c).
REGISTERS_CONSOLE = [
    '1 OE 0f',
    '2 OUT 05',
    '3 SET 0a OUT 0f',
    '4 CLR 03 OUT 0c',
    '5 TGL ff OUT f3',
    '6 WO reads 00',
    '7 IN read-only 00',
    '8 counters up',
    '9 CYCLE ro',
    '10 DMEM reset 00',
    '11 DMEM sb 1122aa44',
]
# Its GPIO writes as the pins show them: OE = 0x0f, then OUT = 0x05, 0x0f, 0x0c, 0xf3.
REGISTERS_PINS = [(0x00, 0x0f), (0x05, 0x0f), (0x0f, 0x0f), (0x0c, 0x0f), (0xf3, 0x0f)]

# week1_arith: one line per check of the adder and the comparator (fw/demos/week1_arith.c).
WEEK1_CONSOLE = [f'{number:2} ok' for number in range(1, 23)]
# The Week 1 lab's split wrapper: two 16-bit adders, the low half's cout is the high half's cin, so a
# wrong cout shows. The program needs about 1 100 cycles; the budget only makes a lost one end quickly.
SPLIT_WRAPPER = 'rtl/core/week1_split/alu_adder.sv'
STUDENT_ADDER = 'tests/core_blocks/student/adder.sv'
SPLIT_BUDGET = 100_000
SPLIT_JOBS = min(4, os.cpu_count() or 1)  # CTest runs other tests beside this build
COUNTS = re.compile(r' (cycles|steps)=([0-9]+) instret=([0-9]+) ')

# toggle, built short: the delay between steps, and two rounds so that the round loop repeats.
TOGGLE_STEP_CYCLES = 300
TOGGLE_ROUNDS = 2
TOGGLE_DEFINES = f'-DSTEP_CYCLES={TOGGLE_STEP_CYCLES} -DROUNDS={TOGGLE_ROUNDS}'


def toggle_round():
    """OUT after each step of one round, written out from the description in toggle.c."""
    up = [1 << pin for pin in range(8)]          # GPIO0 lights, then the light moves to GPIO7
    down = [1 << pin for pin in range(6, -1, -1)]  # and back to GPIO0
    return up + down + [0xfe, 0x01, 0x00]        # every LED flips, flips back, then all off


# button_counter: GPIO6 up, GPIO7 down, GPIO5 done; the count on GPIO0-4 (fw/demos/button_counter.c).
UP, DOWN, DONE = 6, 7, 5
# The main script, at the default 20 000-cycle hold: presses 30 000 cycles apart, so none overlap.
# Down from 0 wraps to 31, and up from 31 wraps to 0.
BUTTON_SCRIPT = [
    (1_000, UP), (31_000, UP), (61_000, UP), (91_000, DOWN), (121_000, DOWN), (151_000, DOWN),
    (181_000, DOWN), (211_000, UP), (241_000, UP), (271_000, DONE),
]
BUTTON_COUNTS = [1, 2, 3, 2, 1, 0, 31, 0, 1]
# A 5 000-cycle hold: a press is seen only if the firmware reads IN while it is held.
SHORT_HOLD = 5_000
SHORT_SCRIPT = [(1_000, UP), (8_000, UP), (15_000, DOWN), (22_000, DONE)]
SHORT_COUNTS = [1, 2, 1]
# At ut the count is of steps; a short hold keeps the run short.
UT_HOLD = 500
UT_SCRIPT = [(500, UP), (1_500, DOWN), (2_500, DOWN), (3_500, DONE)]
UT_COUNTS = [1, 0, 31]
# Buttons already held when the firmware first reads IN, from cycle (or step) 0: each is still one
# press. The budget only makes a missed Done fail quickly.
START_SCRIPT = [(0, UP), (30_000, DONE)]
START_COUNTS = [1]
DONE_AT_START = [(0, DONE)]
UT_START_SCRIPT = [(0, UP), (1_000, DONE)]
START_BUDGET = 100_000


class CheckFailed(AssertionError):
    pass


def check(condition, message):
    if not condition:
        raise CheckFailed(message)


def build(fw, directory, demos, defines=''):
    """Build demos from the firmware tree fw with the project's own Makefile and managed tools."""
    env = {k: v for k, v in os.environ.items() if not k.startswith(('MAKE', 'GNUMAKE')) and k != 'RISCV_TOOLS'}
    args = [str(MAKE), '-C', str(fw), f'BUILD={directory}', f'DEMOS={" ".join(demos)}']
    if defines:
        args.append(f'EXTRA_CFLAGS={defines}')
    result = subprocess.run(args, capture_output=True, text=True, env=env)
    check(result.returncode == 0, f'firmware build failed\n{result.stdout}{result.stderr}')
    return directory


def split_simulator(tree, like, build, adder):
    """Configure build from tree as like is configured, with the split wrapper and adder as
    alu_adder, and build its simulator. An earlier build directory is configured again and reused."""
    cache = {}
    if (like / 'CMakeCache.txt').is_file():
        for line in (like / 'CMakeCache.txt').read_text(errors='replace').splitlines():
            if (match := re.fullmatch(r'([A-Za-z_][A-Za-z0-9_.-]*):[A-Z]+=(.*)', line)):
                cache[match[1]] = match[2]
    check('CMAKE_COMMAND' in cache and 'CMAKE_CXX_COMPILER' in cache,
          f'{like} is not a configured build directory of this project')
    sources = f'{tree / SPLIT_WRAPPER};{adder}'
    env = {k: v for k, v in os.environ.items() if not k.startswith(('MAKE', 'GNUMAKE'))}
    steps = [[cache['CMAKE_COMMAND'], '-S', str(tree), '-B', str(build), '-G', cache.get('CMAKE_GENERATOR', 'Unix Makefiles'),
              f'-DCMAKE_CXX_COMPILER={cache["CMAKE_CXX_COMPILER"]}', f'-DCMAKE_BUILD_TYPE={cache.get("CMAKE_BUILD_TYPE", "")}',
              f'-DCMAKE_CXX_FLAGS={cache.get("CMAKE_CXX_FLAGS", "")}', f'-DKALAM_RTL_SRC_alu_adder={sources}'],
             [cache['CMAKE_COMMAND'], '--build', str(build), '--target', 'kalam-vp-sim', '--parallel', str(SPLIT_JOBS)]]
    for step in steps:
        result = subprocess.run(step, capture_output=True, text=True, env=env)
        tail = '\n'.join((result.stdout + result.stderr).splitlines()[-30:])
        check(result.returncode == 0, f'week1_split: {" ".join(step[:2])} {step[2]} failed in {build}\n{tail}')
    check(f'KALAM_RTL_SRC_alu_adder:STRING={sources}' in (build / 'CMakeCache.txt').read_text(errors='replace'),
          f'week1_split: {build} does not use {sources} for alu_adder')
    return build / 'vp/kalam-vp-sim'


class Runner:
    def __init__(self, vp_root, simulator, build_dir):
        self.script = vp_root / 'vp/kalam_vp.py'
        self.where = ['--simulator', str(simulator)] if simulator else ['--build', str(build_dir)]

    def run(self, label, elf, preset, *options, timeout=300):
        command = [sys.executable, '-I', '-B', str(self.script), 'run', str(elf), '--preset', preset,
                   *map(str, options), *self.where]
        try:
            result = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            raise CheckFailed(f'{label}: the runner did not finish within {timeout} s') from None
        return Run(label, result)


class Run:
    """One runner result, its output lines sorted by kind."""

    def __init__(self, label, result):
        self.label, self.code = label, result.returncode
        self.stdout, self.stderr = result.stdout.decode(errors='replace'), result.stderr.decode(errors='replace')
        lines = self.stdout.splitlines()
        self.result = lines[-1] if lines else ''
        self.gpio, self.presses, self.inputs, self.console = [], [], [], []
        for line in lines[:-1]:
            if match := GPIO_LINE.fullmatch(line):
                self.gpio.append((int(match[1]), int(match[2], 16), int(match[3], 16)))
            elif match := PRESS_LINE.fullmatch(line):
                self.presses.append((int(match[1]), int(match[2])))
            elif match := INPUTS_LINE.fullmatch(line):
                self.inputs.append(match[1])
            else:
                check(not line.startswith('kalam-vp: '), f'{label}: unexpected runner line {line!r}\n{self.stdout}')
                self.console.append(line)

    def passed(self, preset):
        check(self.code == 0 and self.result.startswith(f'kalam-vp: PASS exit=0 preset={preset} '),
              f'{self.label}: expected PASS exit=0 as the last line, got exit {self.code}: {self.result!r}\n'
              f'stdout:\n{self.stdout[-3000:]}\nstderr:\n{self.stderr[-2000:]}')
        return self


def counted(run, expected):
    lines = [line for line in run.console if line.startswith('count=')]
    check(lines == [f'count={n}' for n in expected] and lines == run.console,
          f'{run.label}: count lines {run.console} are not {[f"count={n}" for n in expected]}')


def registers_cases(runner, images):
    elf = images / 'registers.elf'
    plain = {}
    for preset in ('ut', 'lt'):
        run = runner.run(f'registers_{preset}', elf, preset).passed(preset)
        check(run.console == REGISTERS_CONSOLE and not run.gpio and not run.presses and not run.inputs,
              f'{run.label}: console {run.console} is not {REGISTERS_CONSOLE}')
        plain[preset] = run.result
        print(f'FW_DEMO_PASS {run.label} steps={len(run.console)}', flush=True)
    for preset in ('ut', 'lt'):
        run = runner.run(f'registers_{preset}_pins', elf, preset, '--pins').passed(preset)
        check(run.console == REGISTERS_CONSOLE, f'{run.label}: console {run.console} is not {REGISTERS_CONSOLE}')
        check([(out, oe) for _, out, oe in run.gpio] == REGISTERS_PINS,
              f'{run.label}: pins {run.gpio} are not OUT/OE {REGISTERS_PINS}')
        check(run.inputs == [''] and not run.presses, f'{run.label}: inputs {run.inputs}, presses {run.presses}')
        check(run.result == plain[preset], f'{run.label}: the board changed the result line:\n'
                                           f'{run.result}\n{plain[preset]}')
        print(f'FW_DEMO_PASS {run.label} pin_changes={len(run.gpio)}', flush=True)


def week1_cases(runner, images):
    for preset in ('ut', 'lt'):
        run = runner.run(f'week1_arith_{preset}', images / 'week1_arith.elf', preset).passed(preset)
        check(run.console == WEEK1_CONSOLE, f'{run.label}: console {run.console} is not {WEEK1_CONSOLE}')
        print(f'FW_DEMO_PASS {run.label} checks={len(run.console)}', flush=True)


def week1_split_cases(runner, images):
    elf = images / 'week1_arith.elf'
    for preset in ('ut', 'lt'):
        model = runner.run(f'week1_split_model_{preset}', elf, preset, '--max-cycles', SPLIT_BUDGET).passed(preset)
        check(model.console == WEEK1_CONSOLE, f'{model.label}: console {model.console} is not {WEEK1_CONSOLE}')
        counts = COUNTS.search(model.result)
        check(counts is not None, f'{model.label}: no counts in {model.result!r}')
        # shadow first: a wrong block stops it at the first wrong sum, where rtl may run on lost.
        for view in ('shadow', 'rtl'):
            run = runner.run(f'week1_split_{view}_{preset}', elf, preset, '--set', f'views.alu_adder={view}',
                             '--max-cycles', SPLIT_BUDGET).passed(preset)
            check(run.console == WEEK1_CONSOLE, f'{run.label}: console {run.console} is not {WEEK1_CONSOLE}')
            views = re.search(r' views: (.*)$', run.result)
            check(views is not None and f'alu_adder={view}' in views[1].split(),
                  f'{run.label}: the result line does not say views: alu_adder={view}: {run.result!r}')
            check(COUNTS.search(run.result) and COUNTS.search(run.result).groups() == counts.groups(),
                  f'{run.label}: counts differ from the model\'s: {run.result!r} against {model.result!r}')
            print(f'FW_DEMO_PASS {run.label} checks={len(run.console)} {counts[1]}={counts[2]} instret={counts[3]}', flush=True)


def toggle_cases(runner, images):
    elf = images / 'toggle.elf'
    expected = [(0x00, 0xff)] + [(out, 0xff) for out in toggle_round() * TOGGLE_ROUNDS]
    for preset in ('ut', 'lt'):
        run = runner.run(f'toggle_{preset}', elf, preset, '--pins').passed(preset)
        check(not run.console and not run.presses and run.inputs == [''],
              f'{run.label}: console {run.console}, presses {run.presses}, inputs {run.inputs}')
        check([(out, oe) for _, out, oe in run.gpio] == expected,
              f'{run.label}: pins {[(hex(o), hex(e)) for _, o, e in run.gpio]} are not '
              f'{[(hex(o), hex(e)) for o, e in expected]}')
        cycles = [cycle for cycle, _, _ in run.gpio]
        check(cycles == sorted(cycles), f'{run.label}: pin changes out of order: {cycles}')
        # cycles[0] is the OE write and cycles[1] the first OUT_SET, right after it. Every later OUT
        # change follows a wait of STEP_CYCLES on the cycle counter.
        gaps = [b - a for a, b in zip(cycles[1:], cycles[2:])]
        check(all(TOGGLE_STEP_CYCLES <= gap < 2 * TOGGLE_STEP_CYCLES for gap in gaps),
              f'{run.label}: steps are not {TOGGLE_STEP_CYCLES} to {2 * TOGGLE_STEP_CYCLES - 1} cycles apart: {gaps}')
        print(f'FW_DEMO_PASS {run.label} steps={len(run.gpio) - 1} gaps={min(gaps)}..{max(gaps)}', flush=True)


def button_run(runner, elf, label, preset, script, counts, hold=None, budget=None):
    options = ['--pins'] + (['--hold-cycles', hold] if hold is not None else [])
    options += ['--max-cycles', budget] if budget is not None else []
    for cycle, pin in script:
        options += ['--press', f'{cycle}:{pin}']
    run = runner.run(label, elf, preset, *options).passed(preset)
    counted(run, counts)
    check(run.presses == script, f'{run.label}: applied presses {run.presses} are not the script {script}')
    check(run.inputs == [','.join(f'{cycle}:{pin}' for cycle, pin in script)],
          f'{run.label}: inputs record {run.inputs} does not list the script {script}')
    check([(out, oe) for _, out, oe in run.gpio] == [(0x00, 0x1f)] + [(n, 0x1f) for n in counts],
          f'{run.label}: LEDs {[(hex(o), hex(e)) for _, o, e in run.gpio]} do not show the counts {counts}')
    print(f'FW_DEMO_PASS {run.label} counts={",".join(map(str, counts))}', flush=True)


def button_cases(runner, images):
    elf = images / 'button_counter.elf'
    button_run(runner, elf, 'button_counter_lt', 'lt', BUTTON_SCRIPT, BUTTON_COUNTS)
    button_run(runner, elf, f'button_counter_lt_hold_{SHORT_HOLD}', 'lt', SHORT_SCRIPT, SHORT_COUNTS, SHORT_HOLD)
    button_run(runner, elf, f'button_counter_ut_hold_{UT_HOLD}', 'ut', UT_SCRIPT, UT_COUNTS, UT_HOLD)
    button_run(runner, elf, 'button_counter_lt_up_from_start', 'lt', START_SCRIPT, START_COUNTS, budget=START_BUDGET)
    button_run(runner, elf, 'button_counter_lt_done_from_start', 'lt', DONE_AT_START, [], budget=START_BUDGET)
    button_run(runner, elf, 'button_counter_ut_up_from_start', 'ut', UT_START_SCRIPT, START_COUNTS, UT_HOLD,
               START_BUDGET)


CASES = {'registers': registers_cases, 'week1_arith': week1_cases, 'toggle': toggle_cases,
         'button_counter': button_cases}


def checks(args, scratch):
    fw = args.fw.resolve()
    if args.week1_split:
        tree = args.vp_root.resolve()
        adder = args.adder.resolve() if args.adder else tree / STUDENT_ADDER
        simulator = split_simulator(tree, args.like.resolve(), args.week1_split.resolve(), adder)
        week1_split_cases(Runner(tree, simulator, None), build(fw, scratch / 'fw', ['week1_arith']))
        return
    runner = Runner(args.vp_root.resolve(), args.simulator and args.simulator.resolve(), args.build and args.build.resolve())
    wanted = args.only or list(CASES)
    images = {}
    if any(name != 'toggle' for name in wanted):
        default = build(fw, scratch / 'fw', [name for name in wanted if name != 'toggle'])
        images.update((name, default) for name in wanted if name != 'toggle')
    if 'toggle' in wanted:
        images['toggle'] = build(fw, scratch / 'fw-short', ['toggle'], TOGGLE_DEFINES)
    for name in wanted:
        CASES[name](runner, images[name])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    where = parser.add_mutually_exclusive_group(required=True)
    where.add_argument('--simulator', type=Path, help='the kalam-vp-sim executable to run')
    where.add_argument('--build', type=Path, help='configured project build directory (the runner builds the simulator)')
    where.add_argument('--week1-split', type=Path, metavar='DIR',
                       help="build a simulator in DIR (new, or made here before) with the Week 1 lab's split adder, "
                            'and run week1_arith on it in model, shadow and rtl view; needs --like')
    parser.add_argument('--like', type=Path, metavar='BUILD',
                        help='with --week1-split: the configured build whose CMake, compiler, build type and flags DIR uses')
    parser.add_argument('--adder', type=Path,
                        help=f'with --week1-split: the adder module for the wrapper (default: {STUDENT_ADDER}, a correct one)')
    parser.add_argument('--scratch', type=Path, help='empty or absent directory for the firmware builds; kept')
    parser.add_argument('--fw', type=Path, default=ROOT / 'fw', help='firmware tree to build (default: fw/)')
    parser.add_argument('--vp-root', type=Path, default=ROOT,
                        help='tree holding vp/kalam_vp.py, and the sources that --week1-split builds (default: this one)')
    parser.add_argument('--only', action='append', choices=sorted(CASES), help='run only these demos; repeatable')
    args = parser.parse_args()
    if args.week1_split and (args.like is None or args.only):
        parser.error('--week1-split needs --like and runs only its own cases, so not --only')
    try:
        if args.scratch is None:
            with tempfile.TemporaryDirectory(prefix='kalam-fw-demos-') as scratch:
                checks(args, Path(scratch))
        else:
            scratch = args.scratch.resolve()
            check(not scratch.exists() or not any(scratch.iterdir()), f'{scratch} is not empty')
            scratch.mkdir(parents=True, exist_ok=True)
            checks(args, scratch)
    except CheckFailed as failure:
        print(f'FW_DEMO_CHECK_FAILED {failure}', flush=True)
        return 1
    print('FW_DEMO_CHECKS_PASS', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
