#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : kalam_vp.py
# Created     : 2026-12-02
# Description : Command-line runner: load a firmware ELF into the virtual prototype and run it.
# =============================================================================
"""Run Kalam-SoC firmware on the virtual prototype.

    kalam_vp.py run <firmware.elf> --preset ut|lt [--set views.<block>=model|rtl|shadow]...
                    [--max-cycles N] [--build DIR | --simulator PATH] [--verbose]

The runner checks the ELF against the memory map, loads it into instruction memory through the
backdoor, runs it until the firmware writes EXIT (Spec v1.2 SIM-01), prints what the firmware
wrote to PUTC, and ends with one result line naming the preset and each component's level.

--set views.alu_adder=... and --set views.br_cmp=... choose the view of those two core blocks, with
the keys and values of DKSF's kalam.toml: model (the C++ model, the default), rtl (the Verilated
RTL the build was configured with) or shadow (both on the same inputs; the core uses the RTL, and
the run stops at the first output where they differ).

Exit codes:
    0  the firmware wrote EXIT with the value 0
    1  the firmware wrote EXIT with another value (printed in the result line)
    2  refused before the run: bad arguments, unknown preset, an ELF that cannot run here, or a
       configuration the platform does not admit
    3  the cycle budget ran out before EXIT
    4  the simulator failed: it could not be found or built, or the model stopped with an error
    5  shadow mismatch: a block's RTL and model gave different outputs (printed in the result line)
    6  the CPU halted before EXIT: ECALL, EBREAK, an illegal instruction or a misaligned access
       (CORE-09 to CORE-11; the cause and pc are printed in the result line)
"""
import argparse
from pathlib import Path
import json
import os
import re
import subprocess
import sys
import tempfile
import tomllib

sys.path.insert(0, str(Path(__file__).resolve().parent))
import elf_image  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CONFIGS = ROOT / 'configs'
REGMAP = ROOT / 'spec' / 'regmap.yaml'
SIMULATOR_TARGET = 'kalam-vp-sim'
DEFAULT_BUILD = ROOT.parent / f'{ROOT.name}-build'
DEFAULT_MAX_CYCLES = 1_000_000

SUCCESS, FIRMWARE_FAILED, REFUSED, BUDGET, SIMULATOR_FAILED, SHADOW, HALTED = 0, 1, 2, 3, 4, 5, 6
SIMULATOR_REFUSED = 3  # kalam-vp-sim: the platform did not admit the configuration or the image
PRESET_NAME = re.compile(r'[a-z][a-z0-9-]*')
RUNGS = ('ut', 'lt')
RUNG_NAMES = {'ut': 'untimed', 'lt': 'loosely timed'}
# Core blocks with a selectable view, and the CCI parameter each kalam.toml key maps to.
VIEW_BLOCKS = ('alu_adder', 'br_cmp')
VIEWS = ('model', 'rtl', 'shadow')
VIEW_PARAMETER = 'soc.cpu0.core.{}.view'
# Why the CPU halted (CORE-09 to CORE-11), as the platform names it.
HALT_CAUSES = ('ecall', 'ebreak', 'illegal', 'misaligned_load', 'misaligned_store', 'misaligned_target')
# A number as the simulator writes it: ASCII decimal digits only (str.isdigit() also takes '²').
DECIMAL = re.compile(r'[0-9]+')
# A shadow mismatch is a failure whose whole detail is the platform's code, then the block and
# port, both values, the cycle and the pc. The code anywhere else (a file path, another message)
# is not a mismatch.
SHADOW_MISMATCH = re.compile(r'SHADOW_MISMATCH ((?:' + '|'.join(VIEW_BLOCKS) + r')\.\w+ '
                             r'rtl=0x[0-9a-fA-F]+ model=0x[0-9a-fA-F]+ at cycle \d+, pc=0x[0-9a-fA-F]+)')


class Refused(Exception):
    """Input refused before the run (exit code 2)."""


class SimulatorFailed(Exception):
    """The simulator could not run or reported an error (exit code 4)."""


def start(command, what, **options):
    """Run a program; a program that cannot be started is a simulator failure, not a firmware one."""
    try:
        return subprocess.run([str(part) for part in command], **options)
    except OSError as error:
        raise SimulatorFailed(f'cannot start {what} {command[0]}: {error.strerror or error}') from None


def memory_map():
    """IMEM and DMEM regions at their Spec v1.2 default sizes, from the register source."""
    memories = {m['name']: m for m in json.loads(REGMAP.read_text())['memories']}
    return (elf_image.Region('IMEM', memories['imem']['base'], memories['imem']['default_bytes']),
            elf_image.Region('DMEM', memories['dmem']['base'], memories['dmem']['default_bytes']))


def available_presets():
    return sorted(p.stem for p in CONFIGS.glob('*.toml') if PRESET_NAME.fullmatch(p.stem))


def load_preset(name):
    """Return (rung, quantum_cycles or None) for the preset `name`."""
    if not PRESET_NAME.fullmatch(name) or not (CONFIGS / f'{name}.toml').is_file():
        raise Refused(f'unknown preset {name!r}; available: {", ".join(available_presets()) or "none"}')
    path = CONFIGS / f'{name}.toml'
    try:
        data = tomllib.loads(path.read_text())
    except (tomllib.TOMLDecodeError, UnicodeDecodeError) as error:
        raise Refused(f'preset {name}: {path} is not valid TOML: {error}') from None
    unknown = set(data) - {'rung', 'soc'}
    soc = data.get('soc', {})
    if isinstance(soc, dict):
        unknown |= {f'soc.{key}' for key in soc if key != 'quantum_cycles'}
    else:
        unknown.add('soc')
    if unknown:
        raise Refused(f'preset {name}: unknown setting(s) {", ".join(sorted(unknown))}')
    rung = data.get('rung')
    if rung not in RUNGS:
        raise Refused(f'preset {name}: rung must be one of {", ".join(RUNGS)}, not {rung!r}')
    quantum = soc.get('quantum_cycles')
    if quantum is not None and (type(quantum) is not int or quantum != 1):
        raise Refused(f'preset {name}: soc.quantum_cycles must be 1 (the only quantum this runner supports), '
                      f'not {quantum!r}')
    return rung, quantum


def chosen_views(sets):
    """Return {block: view} for the --set options, or raise Refused naming every bad one."""
    views, reasons = {}, []
    for text in sets:
        key, sep, value = text.partition('=')
        key, value = key.strip(), value.strip()
        # As in TOML: the view bare, or inside one matching pair of quotes.
        if len(value) >= 2 and value[0] == value[-1] and value[0] in '"\'':
            value = value[1:-1]
        section, _, block = key.partition('.')
        if not sep or section != 'views' or not block:
            reasons.append(f'--set {text}: write --set views.<block>=<view>; the runner takes only view '
                           f'settings ({", ".join("views." + b for b in VIEW_BLOCKS)})')
        elif block not in VIEW_BLOCKS:
            reasons.append(f'--set {text}: {block} has no selectable view in this simulator; '
                           f'the blocks with one are {", ".join(VIEW_BLOCKS)}')
        elif value not in VIEWS:
            reasons.append(f'--set {text}: the view must be one of {", ".join(VIEWS)}, not {value!r}')
        elif block in views:
            reasons.append(f'--set views.{block} is given twice')
        else:
            views[block] = value
    if reasons:
        raise Refused('\n'.join(reasons))
    return views


def find_simulator(args):
    """Return the simulator path, building it in the selected build directory if needed."""
    if args.simulator is not None:
        if not (args.simulator.is_file() and os.access(args.simulator, os.X_OK)):
            raise SimulatorFailed(f'simulator {args.simulator} is not an executable file')
        # The file just checked is the one that runs: never a same-named program found on PATH.
        return args.simulator.resolve()
    build = args.build.resolve()
    cache = build / 'CMakeCache.txt'
    if not cache.is_file():
        raise SimulatorFailed(f'{build} is not a configured build directory; configure and build the '
                              'project as docs/GETTING_STARTED.md says, or pass --build DIR')
    cmake = None
    for line in cache.read_text(errors='replace').splitlines():
        if line.startswith('CMAKE_COMMAND:'):
            cmake = line.split('=', 1)[1]
    if not cmake:
        raise SimulatorFailed(f'{cache} does not name the CMake that configured it')
    # Always ask CMake: it rebuilds a stale simulator and does nothing for a current one.
    result = start([cmake, '--build', build, '--target', SIMULATOR_TARGET], 'CMake', text=True,
                   capture_output=True)
    if result.returncode != 0:
        tail = '\n'.join((result.stdout + result.stderr).splitlines()[-20:])
        raise SimulatorFailed(f'building {SIMULATOR_TARGET} in {build} failed (if the target is unknown, '
                              f'configure the build again):\n{tail}')
    simulator = build / 'vp' / SIMULATOR_TARGET
    if not simulator.is_file():
        raise SimulatorFailed(f'the build finished but {simulator} does not exist')
    return simulator


def unsigned(result, key, bits):
    """The simulator's unsigned number `key`, within its native width, or SimulatorFailed.

    The digit count is bounded before conversion, so int() never sees more digits than the width
    allows and cannot fail (Python refuses decimal strings over 4,300 digits)."""
    text = result.get(key)
    if (text is None or not DECIMAL.fullmatch(text) or len(text) > len(str(2 ** bits - 1))
            or int(text) >= 2 ** bits):
        shown = 'nothing' if text is None else repr(text[:24]) + (f'… ({len(text)} characters)' if len(text) > 24 else '')
        raise SimulatorFailed(f'the simulator reported {key} as {shown}, not an unsigned {bits}-bit decimal number')
    return int(text)


def parse_result(text):
    result, rungs, views = {}, {}, {}
    for line in text.splitlines():
        key, sep, value = line.partition('=')
        if not sep:
            raise SimulatorFailed(f'malformed simulator result line {line!r}')
        if key.startswith('rung.'):
            rungs[key[len('rung.'):]] = value
        elif key.startswith('view.'):
            views[key[len('view.'):]] = value
        else:
            result[key] = value
    if result.get('completion') not in ('exited', 'budget', 'failed', 'halted'):
        raise SimulatorFailed(f'the simulator reported no completion: {text!r}')
    return result, rungs, views


def run(args):
    rung, quantum = load_preset(args.preset)
    views = chosen_views(args.set)
    imem, dmem = memory_map()
    try:
        data = args.firmware.read_bytes()
    except OSError as error:
        raise Refused(f'cannot read {args.firmware}: {error.strerror}') from None
    try:
        image = elf_image.load(data, imem, dmem)
    except elf_image.ImageRefused as error:
        raise Refused(f'{args.firmware}: {error}') from None
    simulator = find_simulator(args)

    with tempfile.TemporaryDirectory(prefix='kalam-vp-run-') as scratch:
        scratch = Path(scratch)
        (scratch / 'image.txt').write_text(''.join(f'{a:08x} {v:08x}\n' for a, v in image.words))
        command = [str(simulator), '--rung', rung, '--budget', str(args.max_cycles),
                   '--image', str(scratch / 'image.txt'), '--console', str(scratch / 'console.bin'),
                   '--result', str(scratch / 'result.txt')]
        if quantum is not None:
            command += ['--quantum', str(quantum)]
        for block, view in sorted(views.items()):
            command += ['--set', VIEW_PARAMETER.format(block), json.dumps(view)]
        env = dict(os.environ, SYSTEMC_DISABLE_COPYRIGHT_MESSAGE='1')
        process = start(command, 'the simulator', capture_output=True, env=env)
        console = (scratch / 'console.bin').read_bytes() if (scratch / 'console.bin').exists() else b''
        sys.stdout.buffer.write(console)
        if console and not console.endswith(b'\n'):
            sys.stdout.buffer.write(b'\n')
        sys.stdout.flush()
        log = (process.stdout + process.stderr).decode(errors='replace').strip()
        if process.returncode == SIMULATOR_REFUSED:
            reasons = [line.split('refused: ', 1)[1] for line in log.splitlines()
                       if line.startswith('kalam-vp-sim: refused: ')]
            if reasons:
                hint = ''
                if any(v != 'model' for v in views.values()) and '.view' in reasons[-1]:
                    hint = ('\n(an rtl or shadow view needs the block in the build: configure it with '
                            '-DKALAM_RTL_SRC_<block>=<your .sv files>; see docs/CORE_BLOCKS.md)')
                raise Refused('the platform did not admit the configuration: '
                              + re.sub(r'^Error: | In file: .*', '', reasons[-1]) + hint)
        if process.returncode != 0 or not (scratch / 'result.txt').exists():
            raise SimulatorFailed(f'the simulator stopped with status {process.returncode}'
                                  + (f':\n{log}' if log else ''))
        if args.verbose and log:
            print(log, file=sys.stderr)
        result, rungs, used = parse_result((scratch / 'result.txt').read_text())

    # The platform must run the views asked for; a block it does not report ran as its model.
    wrong = {b: used.get(b, 'model') for b, v in views.items() if used.get(b, 'model') != v}
    if wrong:
        raise SimulatorFailed('the platform did not use the views asked for: '
                              + ', '.join(f'{b} ran as {v}, not {views[b]}' for b, v in sorted(wrong.items())))

    levels = ' '.join(f'{name}={level}' for name, level in sorted(rungs.items())) or 'none reported'
    # UT has no clock: its count is of logical steps, not clock cycles.
    counts = (f'{"steps" if rung == "ut" else "cycles"}={result.get("cycles", "?")} '
              f'instret={result.get("instret", "?")}')
    where = f'preset={args.preset} ({RUNG_NAMES[rung]}) {counts} components: {levels}'
    shown = {**{b: v for b, v in used.items() if v != 'model'}, **views}
    if shown:
        where += ' views: ' + ' '.join(f'{b}={v}' for b, v in sorted(shown.items()))
    completion = result['completion']
    if completion == 'exited':
        value = unsigned(result, 'exit_value', 64)
        if value == 0:
            print(f'kalam-vp: PASS exit=0 {where}', flush=True)
            return SUCCESS
        print(f'kalam-vp: FAIL exit={value} {where}', flush=True)
        return FIRMWARE_FAILED
    if completion == 'budget':
        print(f'kalam-vp: BUDGET no EXIT within --max-cycles {args.max_cycles} {where}', flush=True)
        return BUDGET
    if completion == 'halted':
        # Every field of the HALT line is required; one the runner cannot read is the simulator's error.
        cause = result.get('halt_cause')
        if cause not in HALT_CAUSES:
            raise SimulatorFailed(f'the simulator reported a CPU halt with an unknown cause {cause!r}')
        pc, instret = unsigned(result, 'halt_pc', 32), unsigned(result, 'instret', 64)
        print(f'kalam-vp: HALT cause={cause} pc=0x{pc:08x} instret={instret} {where}', flush=True)
        return HALTED
    detail = result.get('detail', '')
    mismatch = SHADOW_MISMATCH.fullmatch(detail)
    if mismatch:
        print(f'kalam-vp: SHADOW {mismatch[1]} {where}', flush=True)
        return SHADOW
    print(f'kalam-vp: ERROR {detail or "the model stopped with an error"} {where}', flush=True)
    return SIMULATOR_FAILED


def positive(text):
    try:
        value = int(text, 0)
    except ValueError:
        raise argparse.ArgumentTypeError(f'{text!r} is not an integer') from None
    if not 0 < value < 2 ** 63:
        raise argparse.ArgumentTypeError('must be a positive integer')
    return value


def main(argv=None):
    parser = argparse.ArgumentParser(prog='kalam_vp.py', description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    p = commands.add_parser('run', help='run a firmware ELF to EXIT')
    p.add_argument('firmware', type=Path, help='firmware ELF, for example a build of fw/demos/blink.c')
    p.add_argument('--preset', required=True, help='simulation preset in configs/: ut or lt')
    p.add_argument('--set', action='append', default=[], metavar='views.BLOCK=VIEW',
                   help=f'view of a core block ({", ".join(VIEW_BLOCKS)}): {" | ".join(VIEWS)}; repeatable')
    p.add_argument('--max-cycles', type=positive, default=DEFAULT_MAX_CYCLES,
                   help=f'stop after this many clock cycles without EXIT (default {DEFAULT_MAX_CYCLES})')
    where = p.add_mutually_exclusive_group()
    where.add_argument('--build', type=Path, default=DEFAULT_BUILD,
                       help=f'configured project build directory (default {DEFAULT_BUILD})')
    where.add_argument('--simulator', type=Path, help='use this simulator executable; build nothing')
    p.add_argument('--verbose', action='store_true',
                   help="also print the simulator's own messages, such as each component's parameters")
    args = parser.parse_args(argv)
    try:
        return run(args)
    except Refused as error:
        for reason in str(error).splitlines():
            print(f'kalam-vp: REFUSED {reason}', file=sys.stderr)
        return REFUSED
    except SimulatorFailed as error:
        print(f'kalam-vp: ERROR {error}', file=sys.stderr)
        return SIMULATOR_FAILED


if __name__ == '__main__':
    sys.exit(main())
