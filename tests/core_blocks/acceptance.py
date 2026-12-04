#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : acceptance.py
# Created     : 2026-12-03
# Description : Core-block acceptance: model, rtl and shadow runs checked against the kit.
# =============================================================================
"""Core-block acceptance harness for the B6 alu_adder and B7 br_cmp views.

It runs firmware on dksf-vp at UT and LT with each block as model, rtl or shadow, alone and
together, and with three RTL sources: the reference blocks, the Week 1 wrappers around a student
adder and comparator, and the same wrappers around a planted fault in each. Each run is compared
with the Kalam-SoC SystemC VP Kit's own run of the same program, the same views and the same RTL:
the result (PASS, FAIL, BUDGET, SHADOW or HALT), the EXIT value, the console output and instret,
for a shadow mismatch the block, port, both values and pc, and for a CPU halt the pc and instret.

Usage: python3 -I -B acceptance.py --root <repository root> --kit <kit directory>
       --scratch <empty directory> --cmake <cmake> --make <make> --systemc <SystemC prefix>
       [--python <python for the runner>] [--cxx <c++ compiler>] [--presets ut,lt]
       [--max-cycles N] [--only TEXT]

riscv-none-elf-gcc and verilator are taken from PATH. The kit directory is only read: the harness
copies what it builds into the scratch directory, and nothing from the kit enters the repository.

Exit status: 0 every case passed; 1 a case failed; 2 nothing was compared (an input or tool is
missing, a build failed, or --only matches no case); 3 no case failed but some are BLOCKED: the
build does not have the RTL of a block the row runs as rtl or shadow (the runner's exact refusal
"CPU block view requires RTL: soc.cpu0.core.<block>.view" on stderr, exit 2), or the runner failed
a halted run with "the session parked during a plain run" (exit 4) because it has no HALT result.
"""
import argparse
import json
import pathlib
import re
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent

# Programs that run on today's platform (CPU, memories, counters, GPIO, simulation control). The
# kit's programs are built from the kit's fw/ sources; ours from fw/ in this repository.
KIT_PROGRAMS = ('isa_selftest', 'counters_rules', 'counters', 'blink', 'halt_ecall', 'halt_illegal',
                'halt_misaligned')
OUR_PROGRAMS = ('blink', 'counters')
# The kit's other programs, and why they are not run here. None of them is counted as a pass.
KIT_NOT_RUN = {
    'echo': 'needs the board GPIO stimulus (board.gpio_stim=echo), which the runner does not set',
    'map_unmapped': 'reads peripheral windows the platform does not decode yet (SPI, I2C)',
    'spi_loop': 'needs the SPI master and slave on the platform',
    'spi2spi': 'needs the SPI master and slave on the platform',
    'spis_follow': 'needs the two-chip board',
    'spis_status': 'needs the SPI slave on the platform',
    'spim_regs': 'needs the SPI master on the platform',
    'i2c_regs': 'needs the I2C master and the I2C register device on the platform',
    'i2c_ext': 'needs the I2C master and slave on the platform',
    'i2cm_regs': 'needs the I2C master on the platform',
}

BLOCKS = ('alu_adder', 'br_cmp')
PORT = {'alu_adder': 'sum_o', 'br_cmp': 'taken_o'}

# RTL sources. Paths in `ours` are relative to the repository root, those in `kit` to the kit's
# sc/ directory or absolute; None means the block's default reference source.
VARIANTS = {
    'reference': {'ours': None, 'kit': None},
    'week1': {
        'ours': {'alu_adder': ['rtl/core/week1/alu_adder.sv', 'tests/core_blocks/student/adder.sv'],
                 'br_cmp': ['rtl/core/week1/br_cmp.sv', 'tests/core_blocks/student/comparator.sv']},
        'kit': {'alu_adder': ['../rtl_ref/core/week1/alu_adder.sv', HERE / 'student/adder.sv'],
                'br_cmp': ['../rtl_ref/core/week1/br_cmp.sv', HERE / 'student/comparator.sv']}},
    'planted': {
        'ours': {'alu_adder': ['rtl/core/week1/alu_adder.sv', 'tests/core_blocks/planted/adder.sv'],
                 'br_cmp': ['rtl/core/week1/br_cmp.sv', 'tests/core_blocks/planted/comparator.sv']},
        'kit': {'alu_adder': ['../rtl_ref/core/week1/alu_adder.sv', HERE / 'planted/adder.sv'],
                'br_cmp': ['../rtl_ref/core/week1/br_cmp.sv', HERE / 'planted/comparator.sv']}},
}


def views_for(variant):
    """The view settings run for each RTL source, as {block: view} (a block left out is model)."""
    single = [{b: v} for b in BLOCKS for v in ('rtl', 'shadow')]
    if variant == 'planted':
        return single
    both = [{b: v for b in BLOCKS} for v in ('rtl', 'shadow')]
    return ([{}] if variant == 'reference' else []) + single + both


def views_text(views):
    return ' '.join(f'{b}={v}' for b, v in sorted(views.items())) or 'model'


class Blocked(Exception):
    """An input, tool or build the harness needs is missing: nothing can be compared."""


def run(cmd, cwd=None, log=None, env=None):
    p = subprocess.run([str(c) for c in cmd], cwd=cwd, env=env, text=True,
                       errors='backslashreplace', stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if log:
        pathlib.Path(log).write_text(p.stdout)
    return p.returncode, p.stdout


def need_tool(name):
    path = shutil.which(name)
    if not path:
        raise Blocked(f'{name} is not on PATH')
    return path


# ---- firmware ------------------------------------------------------------------------------------

def build_firmware(args, scratch):
    """Kit programs from the kit's fw/ sources and ours from fw/, both with riscv-none-elf-gcc."""
    gcc = need_tool('riscv-none-elf-gcc')
    kit_fw = scratch / 'kit-fw'
    shutil.copytree(args.kit / 'fw', kit_fw, ignore=shutil.ignore_patterns('build', 'prebuilt'))
    rc, out = run([args.make, '-C', kit_fw, 'CROSS=riscv-none-elf-', 'TOOLCHAIN=gcc',
                   *[f'build/{p}.elf' for p in KIT_PROGRAMS]], log=scratch / 'kit-fw.log')
    if rc:
        raise Blocked(f'the kit firmware did not build with {gcc}: see {scratch / "kit-fw.log"}')
    our_fw = scratch / 'fw'
    rc, out = run([args.make, '-C', args.root / 'fw', f'BUILD={our_fw}'], log=scratch / 'fw.log')
    if rc:
        raise Blocked(f'fw/ did not build: see {scratch / "fw.log"}')
    programs = [('kit', p, kit_fw / 'build' / f'{p}.elf') for p in KIT_PROGRAMS]
    programs += [('dksf-vp', p, our_fw / f'{p}.elf') for p in OUR_PROGRAMS]
    for _, name, elf in programs:
        if not elf.is_file():
            raise Blocked(f'{elf} was not built')
    return programs


# ---- the kit's runs ------------------------------------------------------------------------------

KIT_RESULT = re.compile(r'^KALAM_VP RESULT status=(\w+) code=0x([0-9a-fA-F]+) cycles=(\d+) '
                        r'instret=(\d+).*?(?:\((.*)\))?$')
DETAIL = re.compile(r'(?:core\.)?(\w+)\.(\w+) rtl=(0x[0-9a-fA-F]+) model=(0x[0-9a-fA-F]+) '
                    r'at cycle (\d+), pc=(0x[0-9a-fA-F]+)')


def build_kit(args, scratch, variant):
    """The kit's VP with RTL views of both blocks, from this variant's sources, in scratch."""
    need_tool('verilator')
    kit = scratch / f'kit-{variant}'
    shutil.copytree(args.kit, kit, ignore=shutil.ignore_patterns('build', 'out'))
    cmd = [args.make, '-C', kit / 'sc', f'SYSTEMC_HOME={args.systemc}', f'CXX={args.cxx}',
           'RTL=alu_adder br_cmp']
    for block, files in (VARIANTS[variant]['kit'] or {}).items():
        cmd.append(f'SRC_{block}=' + ' '.join(str(f) for f in files))
    rc, _ = run(cmd, log=scratch / f'kit-{variant}.log')
    binary = kit / 'sc' / 'build' / 'kalam_vp_rtl'
    if rc or not binary.is_file():
        raise Blocked(f'the kit VP ({variant}) did not build: see {scratch / f"kit-{variant}.log"}')
    return kit, binary


def kit_run(kit, binary, elf, views, max_cycles):
    cmd = [binary, 'kalam.toml', '--set', f'run.firmware={elf}', '--set', 'run.boot=backdoor',
           '--set', 'run.quiet=true', '--set', f'run.max_cycles={max_cycles}']
    for b in BLOCKS:
        cmd += ['--set', f'views.{b}={views.get(b, "model")}']
    p = subprocess.run([str(c) for c in cmd], cwd=kit, stdout=subprocess.PIPE,
                       stderr=subprocess.DEVNULL)
    return parse_kit(p.stdout)


def split_lines(data):
    """Captured bytes as lines, each keeping its b'\\n'; only b'\\n' ends a line, so a b'\\r' stays
    in the console it belongs to."""
    parts = data.split(b'\n')
    return [part + b'\n' for part in parts[:-1]] + ([parts[-1]] if parts[-1] else [])


def shown(data):
    """Captured bytes for a message or the report: UTF-8, any other byte as \\xNN."""
    return data.decode('utf-8', 'backslashreplace')


def line_text(line):
    """A line without its b'\\n', as text. Result lines are ASCII; a line with any other byte keeps
    it as \\xNN and so matches no result pattern."""
    return shown(line.removesuffix(b'\n'))


def parse_kit(stdout):
    """The kit's quiet output, as bytes: the console, the SHADOW MISMATCH line of a shadow stop,
    then the RESULT line, which is the last line. Console text that looks like either line is
    console, and the console is kept byte for byte."""
    lines = split_lines(stdout)
    result = KIT_RESULT.match(line_text(lines[-1])) if lines else None
    if result is None:
        return {'status': 'ERROR', 'text': 'no result line: ' + shown(stdout[-400:])}
    console = lines[:-1]
    if result[1] == 'SHADOW' and console and console[-1].startswith(b'SHADOW MISMATCH:'):
        console = console[:-1]
    status = {'PASS': 'PASS', 'FAIL': 'FAIL', 'TIMEOUT': 'BUDGET', 'SHADOW': 'SHADOW'}.get(
        result[1], result[1])
    out = {'status': status, 'exit': int(result[2], 16), 'instret': int(result[4]),
           'console': b''.join(console), 'text': result[0]}
    if status == 'SHADOW':
        d = DETAIL.search(result[5] or '')
        out['mismatch'] = d.groups() if d else None
    if status == 'HALT':
        h = re.search(r'\bat pc=0x([0-9a-fA-F]+)', result[5] or '')
        out['pc'] = int(h[1], 16) if h else None
    return out


# ---- dksf-vp's runs ------------------------------------------------------------------------------

OUR_RESULT = re.compile(r'^kalam-vp: (\w+)(.*)$')
# The runner's exit status for each result (vp/README.md).
RUNNER_CODE = {'PASS': 0, 'FAIL': 1, 'REFUSED': 2, 'BUDGET': 3, 'ERROR': 4, 'SHADOW': 5,
               'HALT': 6}
# What a runner without halt results printed for a halted plain run.
PARKED = 'the session parked during a plain run'
# The runner's refusal of a view the build does not have (an rtl or shadow view needs the block's
# RTL in the build), as the platform words it.
VIEW_UNAVAILABLE = re.compile(r'kalam-vp: REFUSED the platform did not admit the configuration: '
                              r'CPU block view requires RTL: soc\.cpu0\.core\.(\w+)\.view')
# The end of a result line: `preset=<p> (<name>) steps|cycles=N instret=N components: <c>=<level>
# ...`, then the views if any, and nothing after (vp/kalam_vp.py).
LEVELS = re.compile(r' preset=(\S+) \([^)]*\) (?:steps|cycles)=\S+ instret=\S+ '
                    r'components: (\S+=\S+(?: \S+=\S+)*)(?: views: \S+=\S+(?: \S+=\S+)*)?\Z')


def levels(text):
    """The preset and the (component, level) pairs a result line ends with, or None."""
    m = LEVELS.search(text)
    return (m[1], [tuple(pair.split('=', 1)) for pair in m[2].split()]) if m else None


def build_ours(args, scratch, variant):
    """A dksf-vp build directory configured with this variant's RTL sources."""
    build = scratch / f'build-{variant}'
    cmd = [args.cmake, '-S', args.root, '-B', build, f'-DCMAKE_MAKE_PROGRAM={args.make}',
           f'-DCMAKE_CXX_COMPILER={args.cxx}', f'-DKALAM_PYTHON={args.python}']
    for block, files in (VARIANTS[variant]['ours'] or {}).items():
        cmd.append(f'-DKALAM_RTL_SRC_{block}=' + ';'.join(files))
    rc, _ = run(cmd, log=scratch / f'configure-{variant}.log')
    if rc:
        log = scratch / f'configure-{variant}.log'
        raise Blocked(f'dksf-vp ({variant}) did not configure: see {log}')
    rc, _ = run([args.cmake, '--build', build, '--target', 'kalam-vp-sim', '--', '-j8'],
                log=scratch / f'build-{variant}.log')
    if rc:
        raise Blocked(f'dksf-vp ({variant}) did not build: see {scratch / f"build-{variant}.log"}')
    return build


def our_run(args, build, elf, preset, views, max_cycles):
    cmd = [args.python, '-I', '-B', args.root / 'vp' / 'kalam_vp.py', 'run', elf,
           '--preset', preset, '--build', build, '--max-cycles', str(max_cycles)]
    for b, v in sorted(views.items()):
        cmd += ['--set', f'views.{b}={v}']
    p = subprocess.run([str(c) for c in cmd], cwd=args.root, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE)
    return parse_ours(p.stdout, p.stderr, p.returncode)


def parse_ours(stdout, stderr, code):
    """The runner's output (vp/kalam_vp.py), as bytes: a run prints the firmware's console byte for
    byte, then its `kalam-vp:` result as the last line of stdout; console text that looks like a
    result line is console. A run that never starts prints its `kalam-vp: REFUSED` lines, or a
    `kalam-vp: ERROR` line, on stderr instead."""
    lines = split_lines(stdout)
    m = OUR_RESULT.match(line_text(lines[-1])) if lines else None
    if m:
        out = {'status': m[1], 'code': code, 'console': b''.join(lines[:-1]),
               'text': m[0], 'stream': 'stdout'}
        e = re.match(r' exit=(\d+)', m[2])
        if e:
            out['exit'] = int(e[1])
        n = re.search(r'\binstret=(\d+)', m[2])
        if n:
            out['instret'] = int(n[1])
        if m[1] == 'SHADOW':
            d = DETAIL.search(m[2])
            out['mismatch'] = d.groups() if d else None
        if m[1] == 'HALT':
            # The halt's own fields lead the line: `HALT cause=<cause> pc=0x<8 hex> instret=N`.
            h = re.match(r' cause=(\S+) pc=0x([0-9a-fA-F]{8}) instret=(\d+) ', m[2])
            out['cause'], out['pc'], out['instret'] = \
                (h[1], int(h[2], 16), int(h[3])) if h else (None, None, None)
        return out
    early = [OUR_RESULT.match(line) for line in shown(stderr).split('\n')]
    early = [m for m in early if m and m[1] in ('REFUSED', 'ERROR')]
    if early and all(m[1] == early[0][1] for m in early):
        return {'status': early[0][1], 'code': code, 'console': stdout,
                'text': ' / '.join(m[0] for m in early), 'stream': 'stderr',
                'lines': [m[0] for m in early]}
    return {'status': 'ERROR', 'code': code,
            'text': f'no result line (exit {code}): ' + shown((stdout + stderr)[-400:])}


# ---- comparison ----------------------------------------------------------------------------------

def compare(ours, kit, views, preset):
    """None when the runs agree, BLOCKED:<why> when a part is missing, else what differs."""
    # A view the build does not have: the runner's own refusal on stderr, exit 2, whose first line
    # is exactly the platform's "requires RTL" for a block this row runs as rtl or shadow. Any
    # other refusal is compared, and fails, even one whose text names the same parameter.
    asked = [b for b, v in views.items() if v != 'model']
    if ours['status'] == 'REFUSED' and ours.get('code') == RUNNER_CODE['REFUSED'] and \
            ours.get('stream') == 'stderr':
        v = VIEW_UNAVAILABLE.fullmatch(ours['lines'][0])
        if v and v[1] in asked:
            return 'BLOCKED:' + ours['text']
    # The kit ends a run in a CPU halt (CORE-09 to CORE-11) with status HALT. A tree whose runner
    # does not report halts yet fails such a run with this one message: a missing part, not a
    # pass. Any other result where the kit halts is compared, and fails.
    if kit['status'] == 'HALT' and ours['status'] == 'ERROR' and \
            ours.get('code') == RUNNER_CODE['ERROR'] and PARKED in ours['text']:
        return 'BLOCKED:the kit halts the CPU here; this runner cannot report a CPU halt: ' + \
            ours['text']
    if ours['status'] != kit['status']:
        return f'result {ours["status"]}, the kit {kit["status"]}'
    if ours.get('code') != RUNNER_CODE.get(ours['status']):
        return f'runner exit status {ours.get("code")} for {ours["status"]}'
    # The run must have been made at the row's level: the runner's result line ends with the
    # preset it ran and the level of each component, and the CPU (soc.cpu0, exactly once) must
    # be at the row's level.
    ran = levels(ours['text'])
    if ran is None or ran[0] != preset or \
            [level for name, level in ran[1] if name == 'soc.cpu0'] != [preset]:
        return f'the run is not at {preset}: {ours["text"][:200]}'
    if kit['status'] == 'HALT':
        # The cause is printed, not compared: the two VPs name causes differently.
        for key in ('pc', 'instret'):
            if ours.get(key) is None or ours.get(key) != kit.get(key):
                return f'{key} {ours.get(key)!r} at the halt, the kit {kit.get(key)!r}'
    if kit['status'] in ('PASS', 'FAIL'):
        for key in ('exit', 'instret', 'console'):
            if ours.get(key) != kit.get(key):
                return f'{key} {ours.get(key)!r}, the kit {kit.get(key)!r}'
    if kit['status'] == 'SHADOW':
        o, k = ours.get('mismatch'), kit.get('mismatch')
        if not o or not k:
            return 'a mismatch line without the block, port, values and pc'
        # Block, port, the two values and pc must agree; the cycle numbers count differently.
        if (o[0], o[1], int(o[2], 16), int(o[3], 16), int(o[5], 16)) != \
                (k[0], k[1], int(k[2], 16), int(k[3], 16), int(k[5], 16)):
            return f'mismatch {o}, the kit {k}'
        if views.get(o[0]) != 'shadow' or o[1] != PORT[o[0]]:
            return f'mismatch names {o[0]}.{o[1]}, which is not a shadowed block\'s output'
    return None


def report_json(results):
    """report.json: the results, with captured bytes shown as text (any non-UTF-8 byte as \\xNN)."""
    def text(value):
        if isinstance(value, bytes):
            return shown(value)
        raise TypeError(f'{type(value).__name__} is not reportable')
    return json.dumps(results, indent=1, default=text)


def selected_labels(only, presets):
    """The label of every case the matrix runs, in order, keeping those that contain `only`."""
    programs = [('kit', p) for p in KIT_PROGRAMS] + [('dksf-vp', p) for p in OUR_PROGRAMS]
    return [label for variant in VARIANTS for views in views_for(variant)
            for origin, name in programs for preset in presets.split(',')
            for label in [f'{variant} {preset} {origin}:{name} {views_text(views)}']
            if only in label]


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--root', type=pathlib.Path, required=True)
    ap.add_argument('--kit', type=pathlib.Path, required=True)
    ap.add_argument('--scratch', type=pathlib.Path, required=True)
    ap.add_argument('--cmake', required=True)
    ap.add_argument('--make', required=True)
    ap.add_argument('--systemc', type=pathlib.Path, required=True)
    ap.add_argument('--python', default=sys.executable)
    ap.add_argument('--cxx', default='g++')
    ap.add_argument('--presets', default='ut,lt')
    ap.add_argument('--max-cycles', type=int, default=20000)
    ap.add_argument('--only', default='')
    args = ap.parse_args()
    args.root, args.kit, args.scratch = (p.resolve() for p in (args.root, args.kit, args.scratch))

    selected = selected_labels(args.only, args.presets)
    if not selected:
        print(f'acceptance: nothing compared: --only {args.only!r} matches no case')
        return 2
    try:
        for path in (args.kit / 'sc' / 'Makefile', args.kit / 'fw' / 'Makefile',
                     args.kit / 'rtl_ref' / 'core' / 'week1' / 'alu_adder.sv',
                     args.systemc / 'include' / 'systemc.h', args.root / 'vp' / 'kalam_vp.py'):
            if not path.is_file():
                raise Blocked(f'{path} is missing')
        args.scratch.mkdir(parents=True, exist_ok=True)
        if any(args.scratch.iterdir()):
            raise Blocked(f'{args.scratch} is not empty')
        programs = build_firmware(args, args.scratch)
        for name, why in sorted(KIT_NOT_RUN.items()):
            print(f'NOT RUN  kit {name}: {why}', flush=True)
        results, counts = [], {'PASS': 0, 'FAIL': 0, 'BLOCKED': 0}
        caught = {b: [] for b in BLOCKS}
        for variant in VARIANTS:
            if not any(label.startswith(f'{variant} ') for label in selected):
                continue
            kit, binary = build_kit(args, args.scratch, variant)
            build = build_ours(args, args.scratch, variant)
            for views in views_for(variant):
                for origin, name, elf in programs:
                    expected = None
                    for preset in args.presets.split(','):
                        label = f'{variant} {preset} {origin}:{name} {views_text(views)}'
                        if label not in selected:
                            continue
                        if expected is None:
                            expected = kit_run(kit, binary, elf, views, args.max_cycles)
                        got = our_run(args, build, elf, preset, views, args.max_cycles)
                        why = compare(got, expected, views, preset)
                        verdict = 'PASS' if why is None else (
                            'BLOCKED' if why.startswith('BLOCKED:') else 'FAIL')
                        counts[verdict] += 1
                        if variant == 'planted' and verdict == 'PASS' and got['status'] == 'SHADOW':
                            caught[got['mismatch'][0]].append(label)
                        line = f'{verdict:7}  {label}  ours: {got["text"][:160]}'
                        if verdict != 'PASS':
                            line += f'\n         kit: {expected["text"][:160]}\n         why: ' + \
                                why.removeprefix('BLOCKED:')[:300]
                        print(line, flush=True)
                        results.append({'case': label, 'verdict': verdict, 'ours': got,
                                        'kit': expected, 'why': why})
        if not args.only:
            for block in BLOCKS:
                ok = bool(caught[block])
                counts['PASS' if ok else 'FAIL'] += 1
                print(f'{"PASS" if ok else "FAIL":7}  planted {block} fault caught by shadow, '
                      f'naming '
                      f'{block}.{PORT[block]}: {len(caught[block])} runs', flush=True)
        (args.scratch / 'report.json').write_text(report_json(results))
        print(f'acceptance: {counts["PASS"]} passed, {counts["FAIL"]} failed, '
              f'{counts["BLOCKED"]} blocked; report {args.scratch / "report.json"}')
        return 1 if counts['FAIL'] else (3 if counts['BLOCKED'] else 0)
    except Blocked as e:
        print(f'acceptance: BLOCKED, nothing compared: {e}')
        return 2


if __name__ == '__main__':
    sys.exit(main())
