#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_checks.py
# Created     : 2026-12-02
# Description : Run firmware through vp/kalam_vp.py and check its results, refusals and exit codes.
# =============================================================================
"""Check the command-line runner end to end.

Runs the blink and counters demos at the ut and lt presets on the real simulator, then a budget
stop, a firmware failure and a model error, and checks every refusal: unknown and malformed
presets, and ELF files that cannot run on Kalam-SoC (Spec v1.2.1 MAP-04, MAP-05, MAP-07, MEM-04).

Run with the managed Python, after configuring the project build (docs/GETTING_STARTED.md):
    python3 -I -B tests/vp/run_checks.py --build <configured build dir> --scratch <empty dir>
"""
import argparse
import os
from pathlib import Path
import re
import selectors
import socket
import shutil
import signal
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
HOME = Path.home()
MAKE = HOME / 'Crucible/tools/make/4.4.1/tool_bin/make'
OBJCOPY = HOME / 'Crucible/tools/riscv-none-elf-gcc/14.2.0/tool_bin/riscv-none-elf-objcopy'
NM = HOME / 'Crucible/tools/riscv-none-elf-gcc/14.2.0/tool_bin/riscv-none-elf-nm'
GDB = HOME / 'Crucible/tools/riscv-none-elf-gcc/14.2.0/tool_bin/riscv-none-elf-gdb'
IMEM_BASE, IMEM_BYTES, DMEM_BASE, DMEM_BYTES = 0x0, 1024, 0x1000_0000, 256
COMPONENTS = ('soc.cnt0', 'soc.cpu0', 'soc.decoder', 'soc.dmem', 'soc.gpio0', 'soc.imem', 'soc.simctl0')
COUNTERS_OUTPUT = re.compile(rb'C=([0-9a-f]{16})\nI=([0-9a-f]{16})\n')

# Firmware for the outcomes the demos never reach. The model error is a byte read from the GPIO
# registers: peripheral sub-word access is undefined (MAP-03), so the model must stop.
EXTRA_DEMOS = {
    'exit_three': 'int main(void) { return 3; }\n',
    'spin': 'int main(void) { for (;;) { } }\n',
    'peripheral_byte': 'int main(void) { return *(volatile unsigned char *)0x20000000u; }\n',
}
# Firmware that halts the CPU (CORE-09 to CORE-11). The label halt_at marks the halting
# instruction, so its pc comes from the ELF's symbols, not from the runner.
HALT_DEMOS = {
    'halt_ecall': ('ecall', 'halt_at: ecall'),
    'halt_illegal': ('illegal', 'halt_at: .word 0'),
    'halt_misaligned_load': ('misaligned_load', 'li t0, 0x10000002\n halt_at: lw t1, 0(t0)'),
}
for _name, (_cause, _code) in HALT_DEMOS.items():
    EXTRA_DEMOS[_name] = ('int main(void) { __asm__ volatile (".globl halt_at\\n' + _code.replace('\n', '\\n') +
                          '" ::: "t0", "t1", "memory"); return 0; }\n')


class CheckFailed(Exception):
    pass


def check(condition, message):
    if not condition:
        raise CheckFailed(message)


def runner(vp_root, *args, cwd=None, timeout=None):
    try:
        result = subprocess.run([sys.executable, '-I', '-B', str(vp_root / 'vp/kalam_vp.py'), *map(str, args)],
                                capture_output=True, cwd=cwd, timeout=timeout)
    except subprocess.TimeoutExpired:
        raise CheckFailed(f'the runner did not finish within {timeout} s: {" ".join(map(str, args))}') from None
    return result.returncode, result.stdout.decode(errors='replace'), result.stderr.decode(errors='replace')


def expect(label, vp_root, code, marker, *args, stream='stderr'):
    rc, out, err = runner(vp_root, *args)
    text = err if stream == 'stderr' else out
    check(rc == code and marker in text,
          f'{label}: expected exit {code} with {marker!r}, got exit {rc}\nstdout: {out[-1500:]}\nstderr: {err[-1500:]}')
    return out


# ---- ELF files built by hand, so each refusal has exactly one fault -------------------------

def elf(segments, *, entry=IMEM_BASE, flags=0, machine=243, elf_type=2, ident=b'\x7fELF\x01\x01\x01'):
    """A minimal ELF32 executable; segments are (type, paddr, payload, memsz, vaddr)."""
    header_size, phdr_size = 52, 32
    offset = header_size + phdr_size * len(segments)
    phdrs, payloads = b'', b''
    for p_type, paddr, payload, memsz, vaddr in segments:
        phdrs += struct.pack('<IIIIIIII', p_type, offset + len(payloads), vaddr, paddr, len(payload), memsz, 5, 4)
        payloads += payload
    header = ident + bytes(16 - len(ident)) + struct.pack(
        '<HHIIIIIHHHHHH', elf_type, machine, 1, entry, header_size, 0, flags, header_size, phdr_size,
        len(segments), 40, 0, 0)
    return header + phdrs + payloads


def code(paddr=IMEM_BASE, payload=b'\x6f\x00\x00\x00', memsz=None, vaddr=None, p_type=1):
    return (p_type, paddr, payload, len(payload) if memsz is None else memsz, paddr if vaddr is None else vaddr)


BAD_ELVES = [
    ('not_elf', b'#!/bin/sh\necho hello\n' * 4, 'not an ELF file'),
    ('empty_file', b'', 'not an ELF file'),
    ('elf64', elf([code()], ident=b'\x7fELF\x02\x01\x01'), 'not a 32-bit ELF'),
    ('big_endian', elf([code()], ident=b'\x7fELF\x01\x02\x01'), 'not a little-endian ELF'),
    ('wrong_machine', elf([code()], machine=62), 'is not RISC-V'),
    ('shared_object', elf([code()], elf_type=3), 'not a linked executable'),
    ('compressed', elf([code()], flags=0x1), 'compressed instructions (RVC)'),
    ('float_abi', elf([code()], flags=0x4), 'hardware floating-point ABI'),
    ('rv32e', elf([code()], flags=0x8), 'RV32E'),
    ('entry_not_reset_vector', elf([code()], entry=4), 'is not the reset vector'),
    ('no_program_headers', elf([]), 'no program headers'),
    ('truncated_headers', elf([code()])[:60], 'truncated program header table'),
    ('payload_beyond_file', elf([code()])[:-2], 'beyond the end of the file'),
    ('file_larger_than_memory', elf([code(payload=bytes(8), memsz=4)]), 'exceeds its memory size'),
    # A segment that occupies no memory may still not carry file bytes.
    ('file_bytes_without_memory', elf([code(), code(paddr=DMEM_BASE, payload=bytes(4), memsz=0)]),
     'exceeds its memory size'),
    ('outside_both_memories', elf([code(), code(paddr=0x3000_0000)]), 'does not fit in IMEM'),
    ('past_imem_end', elf([code(), code(paddr=IMEM_BYTES - 4, payload=bytes(8))]), 'does not fit in IMEM'),
    ('past_dmem_end', elf([code(), code(paddr=DMEM_BASE, payload=b'', memsz=DMEM_BYTES + 4)]), 'does not fit'),
    ('initialised_dmem', elf([code(), code(paddr=DMEM_BASE, payload=b'\x01\x00\x00\x00')]),
     'initialised data in DMEM'),
    ('overlapping', elf([code(payload=bytes(8)), code(paddr=4)]), 'overlaps segment 0'),
    ('load_differs_from_run', elf([code(vaddr=0x100)]), 'load address and run address differ'),
    ('dynamic', elf([code(), code(p_type=2)]), 'is PT_DYNAMIC'),
    ('interpreter', elf([code(), code(p_type=3)]), 'is PT_INTERP'),
    ('only_dmem', elf([code(paddr=DMEM_BASE, payload=b'', memsz=16)]), 'loads nothing into IMEM'),
]


def refusal_cases(vp_root, scratch):
    no_simulator = scratch / 'no-such-simulator'
    good = scratch / 'tiny.elf'
    good.write_bytes(elf([code()]))
    # Each refusal must come before any simulator is looked for: the named one does not exist.
    for name, data, marker in BAD_ELVES:
        path = scratch / f'{name}.elf'
        path.write_bytes(data)
        expect(f'elf_{name}', vp_root, 2, marker, 'run', path, '--preset', 'lt', '--simulator', no_simulator)
        print(f'VP_REFUSAL_PASS elf_{name}', flush=True)
    expect('missing_elf', vp_root, 2, 'cannot read', 'run', scratch / 'absent.elf', '--preset', 'lt',
           '--simulator', no_simulator)
    print('VP_REFUSAL_PASS missing_elf', flush=True)
    for preset in ('cx', 'LT', '../configs/lt', 'lt.toml', ''):
        expect(f'unknown_preset {preset!r}', vp_root, 2, 'unknown preset', 'run', good, '--preset', preset,
               '--simulator', no_simulator)
    print('VP_REFUSAL_PASS unknown_preset', flush=True)
    for cycles in ('0', '-5', 'many', str(2 ** 63)):
        expect(f'max_cycles {cycles}', vp_root, 2, '--max-cycles', 'run', good, '--preset', 'lt',
               f'--max-cycles={cycles}', '--simulator', no_simulator)
    print('VP_REFUSAL_PASS bad_max_cycles', flush=True)
    # The compiler's empty DMEM segment (no file bytes, no memory) is accepted: the run gets as far
    # as looking for the simulator.
    empty_segment = scratch / 'empty_segment.elf'
    empty_segment.write_bytes(elf([code(), code(paddr=DMEM_BASE, payload=b'', memsz=0)]))
    expect('empty_segment_accepted', vp_root, 4, 'is not an executable file', 'run', empty_segment,
           '--preset', 'lt', '--simulator', no_simulator)
    print('VP_LOADER_PASS empty_segment_accepted', flush=True)
    expect('missing_simulator', vp_root, 4, 'is not an executable file', 'run', good, '--preset', 'lt',
           '--simulator', no_simulator)
    expect('unconfigured_build', vp_root, 4, 'is not a configured build directory', 'run', good,
           '--preset', 'lt', '--build', scratch)
    print('VP_SIMULATOR_FAILED_PASS missing_simulator_and_build', flush=True)

    # Programs that cannot start are a simulator failure (exit 4), not a firmware failure (exit 1).
    stale = scratch / 'stale-build'
    stale.mkdir()
    (stale / 'CMakeCache.txt').write_text(f'CMAKE_COMMAND:INTERNAL={scratch / "no-such-cmake"}\n')
    expect('cmake_cannot_start', vp_root, 4, 'cannot start', 'run', good, '--preset', 'lt', '--build', stale)
    not_a_program = scratch / 'not-a-program'
    not_a_program.write_bytes(b'\x00\x01\x02\x03 this is no executable format\n')
    not_a_program.chmod(0o755)
    expect('simulator_cannot_start', vp_root, 4, 'cannot start', 'run', good, '--preset', 'lt',
           '--simulator', not_a_program)
    # A simulator that starts and then fails is reported with its status, distinctly.
    failing = scratch / 'failing-simulator'
    failing.write_text('#!/bin/sh\necho simulator broke >&2\nexit 3\n')
    failing.chmod(0o755)
    expect('simulator_fails', vp_root, 4, 'the simulator stopped with status 3', 'run', good, '--preset', 'lt',
           '--simulator', failing)
    print('VP_SIMULATOR_FAILED_PASS cannot_start_and_fails', flush=True)


def preset_cases(vp_root, scratch):
    """Malformed presets, each in its own copy of the runner, are refused."""
    cases = [
        ('unknown_key', 'rung = "lt"\nspeed = "fast"\n', 'unknown setting(s) speed'),
        ('unknown_soc_key', 'rung = "lt"\n[soc]\nclock_hz = 25000000\n', 'unknown setting(s) soc.clock_hz'),
        ('rung_cx', 'rung = "cx"\n', 'rung must be one of ut, lt'),
        ('no_rung', '[soc]\nquantum_cycles = 1\n', 'rung must be one of ut, lt'),
        ('quantum_16', 'rung = "lt"\n[soc]\nquantum_cycles = 16\n', 'soc.quantum_cycles must be 1'),
        ('quantum_bool', 'rung = "lt"\n[soc]\nquantum_cycles = true\n', 'soc.quantum_cycles must be 1'),
        ('not_toml', 'rung = \n', 'is not valid TOML'),
    ]
    good = scratch / 'tiny.elf'
    for name, text, marker in cases:
        tree = scratch / 'presets' / name
        for part in ('vp', 'configs'):
            shutil.copytree(vp_root / part, tree / part, ignore=shutil.ignore_patterns('__pycache__'))
        (tree / 'spec').mkdir()
        shutil.copy2(vp_root / 'spec/regmap.yaml', tree / 'spec/regmap.yaml')
        (tree / 'configs/bad.toml').write_text(text)
        expect(f'preset_{name}', tree, 2, marker, 'run', good, '--preset', 'bad',
               '--simulator', scratch / 'no-such-simulator')
        print(f'VP_REFUSAL_PASS preset_{name}', flush=True)


# ---- Real runs ------------------------------------------------------------------------------

def build_firmware(scratch):
    """Build the demos and the extra firmware with the project's firmware build."""
    fw = scratch / 'fw'
    shutil.copytree(ROOT / 'fw', fw, ignore=shutil.ignore_patterns('build'))
    for name, source in EXTRA_DEMOS.items():
        (fw / 'demos' / f'{name}.c').write_text('#include "kalam.h"\n' + source)
    env = {k: v for k, v in os.environ.items() if not k.startswith('MAKE') and k != 'RISCV_TOOLS'}
    demos = ' '.join(('blink', 'counters', *EXTRA_DEMOS))
    result = subprocess.run([str(MAKE), '-C', str(fw), f'BUILD={scratch / "fw-build"}', f'DEMOS={demos}'],
                            capture_output=True, text=True, env=env)
    check(result.returncode == 0, f'firmware build failed\n{result.stdout}{result.stderr}')
    return scratch / 'fw-build'


def loader_matches_objcopy(vp_root, images):
    """The loader's IMEM words are the bytes objcopy extracts, independently of the runner."""
    sys.path.insert(0, str(vp_root / 'vp'))
    import elf_image
    imem = elf_image.Region('IMEM', IMEM_BASE, IMEM_BYTES)
    dmem = elf_image.Region('DMEM', DMEM_BASE, DMEM_BYTES)
    for demo in ('blink', 'counters'):
        words = elf_image.load((images / f'{demo}.elf').read_bytes(), imem, dmem).words
        binary = (images / f'{demo}.bin').read_bytes()
        binary += bytes(-len(binary) % 4)
        expected = tuple((a, int.from_bytes(binary[a:a + 4], 'little')) for a in range(0, len(binary), 4))
        check(words == expected, f'loader words for {demo} differ from objcopy -O binary')
        print(f'VP_LOADER_PASS {demo} words={len(words)}', flush=True)


def result_line(out):
    lines = [line for line in out.splitlines() if line.startswith('kalam-vp: ')]
    check(len(lines) == 1, f'expected one result line, got {lines}\n{out}')
    return lines[0]


def check_result(label, line, verdict, preset):
    rung = preset
    check(line.startswith(f'kalam-vp: {verdict} '), f'{label}: wrong verdict: {line}')
    check(f'preset={preset} ' in line, f'{label}: result line does not name the preset: {line}')
    listed = dict(item.split('=', 1) for item in line.split('components: ', 1)[1].split())
    check(set(listed) == set(COMPONENTS) and set(listed.values()) == {rung},
          f'{label}: components/levels {listed} are not every component at {rung}')
    match = re.search(r'(?:cycles|steps)=(\d+) instret=(\d+)', line)
    check(match is not None, f'{label}: result line has no counts: {line}')
    check(('steps=' in line) == (preset == 'ut'), f'{label}: UT counts must be named steps, LT cycles: {line}')
    return int(match[1]), int(match[2])


def run_cases(vp_root, build, images, scratch):
    for preset in ('ut', 'lt'):
        for demo in ('blink', 'counters'):
            rc, out, err = runner(vp_root, 'run', images / f'{demo}.elf', '--preset', preset, '--build', build)
            label = f'{demo}_{preset}'
            check(rc == 0, f'{label}: exit {rc}\n{out}\n{err}')
            cycles, instret = check_result(label, result_line(out), 'PASS exit=0', preset)
            check(0 < instret <= cycles, f'{label}: implausible counts cycles={cycles} instret={instret}')
            console = out.encode()[:out.encode().index(b'kalam-vp: ')]
            if demo == 'blink':
                check(console == b'' and instret > 8000, f'{label}: blink must print nothing and run its delays')
            else:
                match = COUNTERS_OUTPUT.fullmatch(console)
                check(match is not None, f'{label}: counters output is not C=<16 hex> I=<16 hex>: {console!r}')
                check(0 < int(match[1], 16) and 0 < int(match[2], 16), f'{label}: counters printed zero')
            print(f'VP_RUN_PASS {label} cycles={cycles} instret={instret}', flush=True)

    # A simulator named relative to the current directory is the one that runs.
    here = scratch / 'elsewhere'
    here.mkdir()
    (here / 'sim-local').symlink_to(build / 'vp' / 'kalam-vp-sim')
    rc, out, err = runner(vp_root, 'run', images / 'counters.elf', '--preset', 'lt', '--simulator', './sim-local',
                          cwd=here)
    check(rc == 0, f'relative_simulator: exit {rc}\n{out}\n{err}')
    check_result('relative_simulator', result_line(out), 'PASS exit=0', 'lt')
    print('VP_RUN_PASS relative_simulator', flush=True)

    # The platform's own configuration refusals are refusals (exit 2), whether they are thrown while
    # the session is made or reported by its first advance when elaboration ends.
    platform_refusals = [
        ('simctl_level', 'lt', 'soc.simctl0.abstraction', '"ut"', 'soc.simctl0.abstraction = ut refused'),
        ('gpio_level', 'ut', 'soc.gpio0.abstraction', '"lt"', 'soc.gpio0.abstraction = lt refused'),
        ('cpu_level', 'lt', 'soc.cpu0.abstraction', '"ut"', 'CPU abstraction must match constructed lt view'),
        ('ill_typed', 'lt', 'soc.gpio0.trace_tx', '3', 'conversion from cci_value failed'),
    ]
    for name, preset, parameter, value, marker in platform_refusals:
        wrapper = scratch / f'refusing-{name}'
        wrapper.write_text(f"#!/bin/sh\nexec '{build / 'vp' / 'kalam-vp-sim'}' \"$@\" --set {parameter} '{value}'\n")
        wrapper.chmod(0o755)
        expect(f'platform_{name}', vp_root, 2, marker, 'run', images / 'counters.elf', '--preset', preset,
               '--simulator', wrapper)
        print(f'VP_REFUSAL_PASS platform_{name}', flush=True)

    rc, out, err = runner(vp_root, 'run', images / 'exit_three.elf', '--preset', 'lt', '--build', build)
    check(rc == 1, f'firmware_failure: expected exit 1, got {rc}\n{out}\n{err}')
    check_result('firmware_failure', result_line(out), 'FAIL exit=3', 'lt')
    print('VP_OUTCOME_PASS firmware_failure exit=1', flush=True)

    # LT first: a fault that loses the budget then costs seconds, where UT would take far longer.
    for preset in ('lt', 'ut'):
        rc, out, err = runner(vp_root, 'run', images / 'spin.elf', '--preset', preset, '--max-cycles', 777,
                              '--build', build)
        check(rc == 3, f'budget_{preset}: expected exit 3, got {rc}\n{out}\n{err}')
        cycles, _ = check_result(f'budget_{preset}', result_line(out), 'BUDGET', preset)
        check(cycles == 777, f'budget_{preset}: stopped at {cycles}, not the 777-cycle budget')
        print(f'VP_OUTCOME_PASS budget_{preset} exit=3', flush=True)

    rc, out, err = runner(vp_root, 'run', images / 'peripheral_byte.elf', '--preset', 'lt', '--build', build)
    check(rc == 4, f'model_error: expected exit 4, got {rc}\n{out}\n{err}')
    check_result('model_error', result_line(out), 'ERROR', 'lt')
    print('VP_OUTCOME_PASS model_error exit=4', flush=True)


FAKE_SIMULATOR = """#!{python} -I
# Stands in for kalam-vp-sim where the platform cannot produce the case yet: records its arguments,
# writes the given result file and console, exits 0.
import sys
from pathlib import Path
args = sys.argv[1:]
Path({record!r}).write_text('\\n'.join(args))
option = dict(zip(args[::2], args[1::2]))
Path(option['--console']).write_bytes({console!r})
Path(option['--result']).write_text({result!r})
"""


def fake_simulator(scratch, name, result, console=b''):
    path, record = scratch / f'fake-{name}', scratch / f'fake-{name}.args'
    path.write_text(FAKE_SIMULATOR.format(python=sys.executable, record=str(record), result=result,
                                          console=console))
    path.chmod(0o755)
    return path, record


SEVEN_RUNGS = ''.join(f'rung.{c}=lt\n' for c in COMPONENTS)


def view_cases(vp_root, scratch, build, images):
    """--set views.<block>=...: refusals, the CCI presets passed on, the views reported, SHADOW."""
    counters = images / 'counters.elf'
    no_simulator = scratch / 'no-such-simulator'
    for name, setting, marker in (
        ('other_block', 'views.gpio=rtl', 'gpio has no selectable view in this simulator'),
        ('core_block_without_view', 'views.decoder=shadow', 'decoder has no selectable view'),
        ('bad_view', 'views.br_cmp=fast', "the view must be one of model, rtl, shadow, not 'fast'"),
        ('bad_view_alu', 'views.alu=fast', "the view must be one of model, rtl, shadow, not 'fast'"),
        ('bad_view_imm_gen', 'views.imm_gen=gate', "the view must be one of model, rtl, shadow, not 'gate'"),
        ('alu_sub_block', 'views.alu_shifter=rtl', 'alu_shifter has no selectable view in this simulator'),
        ('not_a_view', 'run.max_cycles=5', 'the runner takes only view settings'),
        ('no_value', 'views.alu_adder', 'write --set views.<block>=<view>'),
        # A quote is accepted only as one matching pair around the view.
        ('unmatched_quote', 'views.br_cmp="shadow', 'not ' + repr('"shadow')),
        ('trailing_quote', "views.br_cmp=shadow'", 'not ' + repr("shadow'")),
        ('mismatched_quotes', 'views.br_cmp=\'shadow"', 'not ' + repr('\'shadow"')),
        ('quoted_twice', 'views.br_cmp="\'shadow\'"', 'not ' + repr("'shadow'")),
    ):
        expect(f'view_{name}', vp_root, 2, marker, 'run', counters, '--preset', 'lt', '--set', setting,
               '--simulator', no_simulator)
        print(f'VP_REFUSAL_PASS view_{name}', flush=True)
    rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--set', 'views.gpio=rtl',
                          '--set', 'views.br_cmp=shadow', '--set', 'views.br_cmp=rtl', '--simulator', no_simulator)
    check(rc == 2 and err.count('kalam-vp: REFUSED') == 2 and 'views.br_cmp is given twice' in err,
          f'view_reasons_together: exit {rc}\n{err}')
    print('VP_REFUSAL_PASS view_reasons_together', flush=True)

    # The settings reach the simulator as the platform's CCI view presets, and a default
    # run passes none, so its command is the one it was before views existed.
    ran = SEVEN_RUNGS + 'view.alu_adder=rtl\nview.br_cmp=shadow\ncompletion=exited\nexit_value=0\ncycles=5\ninstret=4\n'
    sim, record = fake_simulator(scratch, 'views', ran)
    rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--set', 'views.alu_adder="rtl"',
                          '--set', "views.br_cmp='shadow'", '--simulator', sim)
    passed = record.read_text().split('\n')
    check(rc == 0 and result_line(out).endswith(' views: alu_adder=rtl br_cmp=shadow'),
          f'views_passed: exit {rc}\n{out}\n{err}')
    check(['--set', 'soc.cpu0.core.alu_adder.view', '"rtl"'] == passed[-6:-3] and
          ['--set', 'soc.cpu0.core.br_cmp.view', '"shadow"'] == passed[-3:],
          f'views_passed: the simulator got {passed}')
    rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--simulator', sim)
    check(rc == 0 and '--set' not in record.read_text() and ' views: alu_adder=rtl br_cmp=shadow' in out,
          f'views_default: a default run passed settings, or hid views the platform used\n{out}')
    print('VP_VIEWS_PASS presets_passed_and_reported', flush=True)

    # The whole ALU and the immediate generator are chosen the same way, next to the two others.
    ran = (SEVEN_RUNGS + 'view.alu=shadow\nview.alu_adder=model\nview.br_cmp=model\nview.imm_gen=rtl\n'
           'completion=exited\nexit_value=0\ncycles=5\ninstret=4\n')
    sim, record = fake_simulator(scratch, 'views-alu-imm', ran)
    rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--set', 'views.alu=shadow',
                          '--set', 'views.imm_gen=rtl', '--simulator', sim)
    passed = record.read_text().split('\n')
    check(rc == 0 and result_line(out).endswith(' views: alu=shadow imm_gen=rtl'),
          f'views_alu_imm_gen_passed: exit {rc}\n{out}\n{err}')
    check(['--set', 'soc.cpu0.core.alu.view', '"shadow"'] == passed[-6:-3] and
          ['--set', 'soc.cpu0.core.imm_gen.view', '"rtl"'] == passed[-3:],
          f'views_alu_imm_gen_passed: the simulator got {passed}')
    print('VP_VIEWS_PASS alu_imm_gen_passed_and_reported', flush=True)

    # A view the platform did not apply is an error, never a silent model run.
    sim, _ = fake_simulator(scratch, 'ignored', SEVEN_RUNGS + 'completion=exited\nexit_value=0\n')
    expect('view_not_applied', vp_root, 4, 'alu_adder ran as model, not shadow', 'run', counters, '--preset', 'lt',
           '--set', 'views.alu_adder=shadow', '--simulator', sim)
    print('VP_VIEWS_PASS not_applied_is_error', flush=True)

    # A shadow mismatch is its own outcome, exit 5, naming block, port, both values, cycle and pc,
    # in the form the platform writes it (cpu/iss.cpp).
    mismatch = 'br_cmp.taken_o rtl=0x0 model=0x1 at cycle 42, pc=0x00000044'
    sim, _ = fake_simulator(scratch, 'shadow', SEVEN_RUNGS + 'view.br_cmp=shadow\ncompletion=failed\n'
                            f'cycles=42\ninstret=40\ndetail=SHADOW_MISMATCH {mismatch}\n', console=b'C=1\n')
    rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--set', 'views.br_cmp=shadow',
                          '--simulator', sim)
    line = result_line(out)
    check(rc == 5 and line.startswith(f'kalam-vp: SHADOW {mismatch} preset=lt ') and
          line.endswith(' views: br_cmp=shadow') and out.startswith('C=1\n'),
          f'shadow_code_first: exit {rc}\n{out}\n{err}')
    print('VP_OUTCOME_PASS shadow_code_first exit=5', flush=True)
    for block, port, view in (('alu', 'res_o', 'views.alu=shadow'), ('imm_gen', 'imm_o', 'views.imm_gen=shadow')):
        found = f'{block}.{port} rtl=0x7 model=0x1007 at cycle 12, pc=0x00000020'
        sim, _ = fake_simulator(scratch, f'shadow-{block}', SEVEN_RUNGS + f'view.{block}=shadow\ncompletion=failed\n'
                                f'cycles=12\ninstret=9\ndetail=SHADOW_MISMATCH {found}\n')
        rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--set', view, '--simulator', sim)
        check(rc == 5 and result_line(out).startswith(f'kalam-vp: SHADOW {found} preset=lt ') and
              result_line(out).endswith(f' views: {block}=shadow'), f'shadow_{block}: exit {rc}\n{out}\n{err}')
        print(f'VP_OUTCOME_PASS shadow_{block} exit=5', flush=True)

    # The code anywhere but as the whole detail is no mismatch: a model error whose source path
    # holds it, in either view, a detail missing the mismatch fields, and one where the code does
    # not come first stay ERROR, exit 4.
    path_error = ('Error: kalam/ip/gpio/undefined-subword: soc.gpio0: peripheral byte/halfword access is '
                  'undefined (MAP-03) (cycle 9) In file: /src/kalam-SHADOW_MISMATCH-source/ip/common/src/view.cpp:177')
    for name, detail, views in (('path_model', path_error, ()),
                                ('path_shadow', path_error, ('views.br_cmp=shadow',)),
                                ('fields_missing', 'SHADOW_MISMATCH br_cmp.taken_o', ('views.br_cmp=shadow',)),
                                ('not_first', f'Error: kalam/cpu/report: SHADOW_MISMATCH {mismatch}',
                                 ('views.br_cmp=shadow',))):
        used = 'view.br_cmp=shadow\n' if views else ''
        sim, _ = fake_simulator(scratch, f'not-shadow-{name}', SEVEN_RUNGS + used + 'completion=failed\n'
                                f'cycles=9\ninstret=4\ndetail={detail}\n')
        rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt',
                              *[a for v in views for a in ('--set', v)], '--simulator', sim)
        check(rc == 4 and result_line(out).startswith(f'kalam-vp: ERROR {detail} preset=lt '),
              f'shadow_code_elsewhere_{name}: exit {rc}\n{out}\n{err}')
        print(f'VP_OUTCOME_PASS shadow_code_elsewhere_{name} exit=4', flush=True)
    sim, _ = fake_simulator(scratch, 'other-failure', SEVEN_RUNGS + 'completion=failed\ndetail=bus error\n')
    rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--simulator', sim)
    check(rc == 4 and result_line(out).startswith('kalam-vp: ERROR bus error '), f'other_failure: {rc}\n{out}')
    print('VP_OUTCOME_PASS other_failure_is_error exit=4', flush=True)

    halt_protocol_cases(vp_root, scratch, counters)

    # On the real platform: every view of each block runs counters exactly as the model does.
    simulator = build / 'vp' / 'kalam-vp-sim'
    rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--set', 'views.alu_adder=model',
                          '--simulator', simulator)
    if rc == 2 and 'unconsumed platform preset: soc.cpu0.core.alu_adder.view' in err:
        print('VP_VIEWS_PLATFORM_PENDING the platform in this build has no core-block views yet; '
              'real-platform view runs not checked', flush=True)
        return False
    model = None
    for preset in ('ut', 'lt'):
        for sets in ((), ('views.alu_adder=rtl',), ('views.br_cmp=rtl',), ('views.alu_adder=shadow',),
                     ('views.br_cmp=shadow',), ('views.alu_adder=shadow', 'views.br_cmp=shadow'),
                     ('views.alu=rtl',), ('views.alu=shadow',), ('views.imm_gen=rtl',), ('views.imm_gen=shadow',),
                     # The ALU in rtl does not call the adder; in shadow its model side does.
                     ('views.alu=rtl', 'views.alu_adder=shadow'), ('views.alu=shadow', 'views.alu_adder=rtl'),
                     ('views.alu=shadow', 'views.alu_adder=shadow', 'views.br_cmp=shadow', 'views.imm_gen=shadow'),
                     ('views.alu=rtl', 'views.alu_adder=rtl', 'views.br_cmp=rtl', 'views.imm_gen=rtl')):
            label = f'views_{preset}_' + ('_'.join(s.split('.', 1)[1] for s in sets) or 'model')
            extra = [a for s in sets for a in ('--set', s)]
            rc, out, err = runner(vp_root, 'run', counters, '--preset', preset, *extra, '--simulator', simulator)
            check(rc == 0, f'{label}: exit {rc}\n{out}\n{err}')
            line = result_line(out)
            counts = re.search(r'(?:cycles|steps)=\d+ instret=\d+', line)[0]
            console = out[:out.index('kalam-vp: ')]
            if not sets:
                model = (counts, console)
            check((counts, console) == model, f'{label}: {counts} {console!r} differ from the model run {model}')
            want = ' '.join(sorted(s.split('.', 1)[1] for s in sets))
            check(line.endswith(f' views: {want}') if sets else ' views: ' not in line, f'{label}: {line}')
            print(f'VP_VIEWS_PASS {label} {counts}', flush=True)
    return True


def halt_protocol_cases(vp_root, scratch, counters):
    """A CPU halt is its own outcome, exit 6: cause, 8-digit pc and instret, then the usual counts."""
    halted = SEVEN_RUNGS + 'completion=halted\nhalt_cause=ecall\nhalt_pc=16\ncycles=7\ninstret=4\n'
    for name, sets, used in (('model', (), ''), ('views', ('views.alu_adder=rtl',), 'view.alu_adder=rtl\n'),
                             ('views_alu', ('views.alu=rtl',), 'view.alu=rtl\n')):
        sim, _ = fake_simulator(scratch, f'halt-{name}', halted + used, console=b'C=1\n')
        rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', *[a for v in sets for a in ('--set', v)],
                              '--simulator', sim)
        check(rc == 6, f'halt_{name}: expected exit 6, got {rc}\n{out}\n{err}')
        line = result_line(out)
        check(line.startswith('kalam-vp: HALT cause=ecall pc=0x00000010 instret=4 preset=lt '
                                          '(loosely timed) cycles=7 instret=4 components: ') and
              out.startswith('C=1\n') and
              (line.endswith(' views: ' + sets[0].split('.', 1)[1]) if sets else ' views:' not in line),
              f'halt_{name}: exit {rc}\n{out}\n{err}')
        print(f'VP_OUTCOME_PASS halt_{name} exit=6', flush=True)
    # The largest values of the native widths still print: pc 32 bits, instret 64 bits.
    for name, result, shown in (('pc_max', halted.replace('halt_pc=16', f'halt_pc={2 ** 32 - 1}'),
                                 'pc=0xffffffff instret=4 '),
                                ('instret_max', halted.replace('instret=4', f'instret={2 ** 64 - 1}'),
                                 f'pc=0x00000010 instret={2 ** 64 - 1} ')):
        sim, _ = fake_simulator(scratch, f'halt-{name}', result)
        rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--simulator', sim)
        check(rc == 6 and f'kalam-vp: HALT cause=ecall {shown}' in out, f'halt_{name}: exit {rc}\n{out}\n{err}')
        print(f'VP_OUTCOME_PASS halt_{name} exit=6', flush=True)
    # A halt the runner cannot render is the simulator's error, never a guessed HALT line.
    # Every field of the line is required: cause from the list, pc and instret as the ASCII
    # decimal the simulator writes, within their native widths (pc 32 bits, instret 64). A number
    # longer than Python converts (4,300 digits) must not escape as a traceback.
    for name, result in (('unknown_cause', halted.replace('halt_cause=ecall', 'halt_cause=meltdown')),
                         ('pc_missing', halted.replace('halt_pc=16\n', '')),
                         ('pc_not_ascii_decimal', halted.replace('halt_pc=16', 'halt_pc=\u00b2')),
                         ('pc_hex', halted.replace('halt_pc=16', 'halt_pc=0x10')),
                         ('pc_too_large', halted.replace('halt_pc=16', f'halt_pc={2 ** 32}')),
                         ('instret_missing', halted.replace('instret=4\n', '')),
                         ('instret_not_a_number', halted.replace('instret=4', 'instret=unknown')),
                         ('pc_4301_digits', halted.replace('halt_pc=16', 'halt_pc=' + '9' * 4301)),
                         ('instret_4301_digits', halted.replace('instret=4', 'instret=' + '9' * 4301)),
                         ('instret_too_large', halted.replace('instret=4', f'instret={2 ** 64}'))):
        sim, _ = fake_simulator(scratch, f'halt-{name}', result)
        rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--simulator', sim)
        check(rc == 4 and 'kalam-vp: HALT' not in out and 'kalam-vp: ERROR' in err and 'Traceback' not in err,
              f'halt_{name}: exit {rc}\n{out}\n{err[:600]}')
        print(f'VP_OUTCOME_PASS halt_{name} exit=4', flush=True)

    # The EXIT value is the same kind of field: an unsigned 64-bit decimal, or the simulator's error.
    exited = SEVEN_RUNGS + 'completion=exited\ncycles=7\ninstret=4\n'
    sim, _ = fake_simulator(scratch, 'exit-max', exited + f'exit_value={2 ** 64 - 1}\n')
    rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--simulator', sim)
    check(rc == 1 and f'kalam-vp: FAIL exit={2 ** 64 - 1} preset=lt ' in out, f'exit_value_max: exit {rc}\n{out}\n{err}')
    print('VP_OUTCOME_PASS exit_value_max exit=1', flush=True)
    for name, value in (('missing', None), ('not_a_number', 'zero'), ('too_large', str(2 ** 64)),
                        ('4301_digits', '9' * 4301)):
        sim, _ = fake_simulator(scratch, f'exit-{name}', exited + ('' if value is None else f'exit_value={value}\n'))
        rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', '--simulator', sim)
        check(rc == 4 and 'kalam-vp: ERROR' in err and 'Traceback' not in err and 'kalam-vp: PASS' not in out,
              f'exit_value_{name}: exit {rc}\n{out}\n{err[:600]}')
        print(f'VP_OUTCOME_PASS exit_value_{name} exit=4', flush=True)


FAKE_DEBUG_SIMULATOR = """#!{python} -I
# Stands in for kalam-vp-sim with its GDB server: records its arguments and pid, can start a helper
# in its own process group that holds its output open, writes the given stdout pieces (0.3 s apart)
# and stderr lines, can then close both, writes the given bytes as its endpoint file (to a temporary
# file renamed to the --endpoint path; 'directory' makes a directory there, ('fifo', bytes) a named
# pipe holding those bytes, ('symlink', bytes) a link to a file holding them), waits for the go file
# if there is one (two minutes at most, so a runner that loses it leaves nothing behind for long), then
# ends as told.
import os, signal, subprocess, sys, time
from pathlib import Path
args = sys.argv[1:]
Path({record!r}).write_text('\\n'.join(args))
Path({record!r} + '.pid').write_text(str(os.getpid()))
if {ignore_term!r}:
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
if {helper_seconds!r}:
    helper = Path({record!r} + '.helper.pid')
    subprocess.Popen([sys.executable, '-I', '-c', {helper_code!r}, str(helper), str({helper_ignores_term!r}),
                      str({helper_seconds!r})])
    deadline = time.monotonic() + 10
    while not helper.exists() and time.monotonic() < deadline:
        time.sleep(0.01)
for piece in {stdout_pieces!r}:
    sys.stdout.write(piece)
    sys.stdout.flush()
    time.sleep(0.3)
for line in {stderr!r}:
    sys.stderr.write(line + '\\n')
    sys.stderr.flush()
if {close_output!r}:
    for descriptor in (1, 2):
        os.dup2(os.open(os.devnull, os.O_WRONLY), descriptor)
    time.sleep(0.3)
endpoint = {endpoint!r}
if endpoint is not None and '--endpoint' in args:
    path = args[args.index('--endpoint') + 1]
    if endpoint == 'directory':
        os.mkdir(path)
    elif isinstance(endpoint, tuple):
        kind, data = endpoint
        if kind == 'fifo':
            os.mkfifo(path + '.tmp')
            if data:
                held = os.open(path + '.tmp', os.O_RDWR)
                os.write(held, data)
        else:
            Path(path + '.target').write_bytes(data)
            os.symlink(path + '.target', path + '.tmp')
        os.replace(path + '.tmp', path)
    else:
        Path(path + '.tmp').write_bytes(endpoint)
        os.replace(path + '.tmp', path)
deadline = time.monotonic() + 120
while {go!r} and not Path({go!r}).exists() and time.monotonic() < deadline:
    time.sleep(0.02)
option = dict(zip(args[::2], args[1::2]))
Path(option['--console']).write_bytes({console!r})
if {status!r} == 0:
    Path(option['--result']).write_text({result!r})
if not {close_output!r}:
    for line in {stderr_after!r}:
        sys.stderr.write(line + '\\n')
sys.exit({status!r})
"""
# The fake simulator's helper: stays in its process group with its output pipes, records its pid once
# its SIGTERM disposition is set, and lives for the seconds given.
FAKE_HELPER = """import os, signal, sys, time
if sys.argv[2] == 'True':
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
with open(sys.argv[1] + '.tmp', 'w') as pid:
    pid.write(str(os.getpid()))
os.replace(sys.argv[1] + '.tmp', sys.argv[1])
time.sleep(float(sys.argv[3]))
"""
# What the fake simulator writes in its endpoint file, and the line the runner prints for it.
ENDPOINT_FILE = b'127.0.0.1:4242\n'
ENDPOINT = 'GDB_ENDPOINT 127.0.0.1:4242'
GDB_ENDPOINT = re.compile(r'GDB_ENDPOINT 127\.0\.0\.1:([1-9][0-9]{0,4})')
PASSED = SEVEN_RUNGS + 'completion=exited\nexit_value=0\ncycles=5\ninstret=4\n'
FAILED = SEVEN_RUNGS + 'completion=exited\nexit_value=1\ncycles=5\ninstret=4\n'


def fake_debug_simulator(scratch, name, endpoint=ENDPOINT_FILE, stderr=(), result=PASSED, console=b'C=1\n', status=0,
                         go=None, ignore_term=False, stderr_after=(), stdout_pieces=(), close_output=False,
                         helper_seconds=0, helper_ignores_term=True):
    path, record = scratch / f'fake-gdb-{name}', scratch / f'fake-gdb-{name}.args'
    path.write_text(FAKE_DEBUG_SIMULATOR.format(python=sys.executable, record=str(record), stderr=list(stderr),
                                                result=result, console=console, status=status,
                                                go=str(go) if go else '', ignore_term=ignore_term,
                                                stderr_after=list(stderr_after), stdout_pieces=list(stdout_pieces),
                                                close_output=close_output, endpoint=endpoint,
                                                helper_seconds=helper_seconds, helper_code=FAKE_HELPER,
                                                helper_ignores_term=helper_ignores_term))
    path.chmod(0o755)
    return path, record


def gone(record, who=''):
    """True when the process whose pid the fake simulator (or, with who='.helper', its helper)
    recorded no longer exists."""
    pid = int(Path(f'{record}{who}.pid').read_text())
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return True
    return False


def left_behind(record):
    """The fake processes still alive. They are killed, and a run folder the runner did not remove is
    removed, so a failing runner leaves nothing behind."""
    left = []
    for who, name in (('', 'simulator'), ('.helper', 'helper')):
        pid = Path(f'{record}{who}.pid')
        if pid.exists() and not gone(record, who):
            left.append(name)
            os.kill(int(pid.read_text()), signal.SIGKILL)
    passed = Path(record).read_text().split('\n') if Path(record).exists() else []
    if '--image' in passed:
        shutil.rmtree(Path(passed[passed.index('--image') + 1]).parent, ignore_errors=True)
    return left


def live_runner(vp_root, *args, preexec_fn=None):
    """Start the runner in its own session, as a terminal would; return it and its first stderr line."""
    process = subprocess.Popen([sys.executable, '-I', '-B', str(vp_root / 'vp/kalam_vp.py'), *map(str, args)],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True,
                               preexec_fn=preexec_fn)
    with selectors.DefaultSelector() as selector:
        selector.register(process.stderr, selectors.EVENT_READ)
        first = process.stderr.readline().decode(errors='replace') if selector.select(timeout=30) else ''
    return process, first.rstrip('\n')


def bounded_run(vp_root, seconds, *args):
    """Run the runner for at most `seconds`. Returns its exit code, or None if it was still running
    (it is then killed with its process group), its stdout and stderr, and the seconds it took."""
    started = time.monotonic()
    process = subprocess.Popen([sys.executable, '-I', '-B', str(vp_root / 'vp/kalam_vp.py'), *map(str, args)],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True)
    try:
        out, err = process.communicate(timeout=seconds)
        code = process.returncode
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        out, err = process.communicate()
        code = None
    return code, out.decode(errors='replace'), err.decode(errors='replace'), time.monotonic() - started


def communicate(process):
    try:
        return process.communicate(timeout=60)
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, signal.SIGKILL)
        process.communicate()
        raise CheckFailed(f'the runner did not finish within 60 s: {process.args}') from None


def gdb_cases(vp_root, scratch, counters):
    """--gdb: the endpoint file and CCI presets passed on, the endpoint line printed at once and alone, the
    same console and result as without a debugger, every malformed or missing endpoint file an error,
    refusals, and cancellation before and after the endpoint reaping the simulator's whole group."""
    try:
        gdb_protocol_cases(vp_root, scratch, counters)
    finally:
        # Releases any fake simulator a failing runner left waiting.
        (scratch / 'never.go').touch()


def gdb_protocol_cases(vp_root, scratch, counters):
    no_simulator = scratch / 'no-such-simulator'
    for name, args, marker in (
        ('port_without_gdb', ('--gdb-port', '3333'), '--gdb-port needs --gdb'),
        ('port_too_large', ('--gdb', '--gdb-port', '65536'), "'65536' is not a port number from 0 to 65535"),
        ('port_hex', ('--gdb', '--gdb-port', '0x10'), "'0x10' is not a port number"),
        ('port_negative', ('--gdb', '--gdb-port', '-1'), 'is not a port number'),
    ):
        expect(f'gdb_{name}', vp_root, 2, marker, 'run', counters, '--preset', 'lt', *args, '--simulator', no_simulator)
        print(f'VP_REFUSAL_PASS gdb_{name}', flush=True)
    never = scratch / 'never.go'
    lt = ('run', counters, '--preset', 'lt')

    # The flags become an endpoint file in the run folder and the platform's soc.debug0 presets; the
    # run without --gdb passes neither.
    plain, plain_record = fake_debug_simulator(scratch, 'plain', endpoint=None)
    rc, plain_out, err = runner(vp_root, *lt, '--simulator', plain, timeout=60)
    passed = plain_record.read_text().split('\n')
    check(rc == 0 and 'soc.debug0' not in str(passed) and '--endpoint' not in passed and 'GDB_ENDPOINT' not in err,
          f'gdb_plain: exit {rc}, args {passed}\n{err}')
    for name, args, port in (('default', (), '0'), ('port', ('--gdb-port', '3333'), '3333')):
        endpoint = ENDPOINT.replace('4242', port) if port != '0' else ENDPOINT
        # Only the file says where to connect. The simulator's own output, endpoint-like lines on
        # stdout and stderr among it, is not read for it and not passed on.
        sim, record = fake_debug_simulator(scratch, f'presets-{name}', endpoint=endpoint.split()[1].encode() + b'\n',
                                           stdout_pieces=('GDB_ENDPOINT 127.0.0.1:9998\n',),
                                           stderr=('kalam-vp-sim: a note', 'GDB_ENDPOINT 127.0.0.1:9999'))
        rc, out, err = runner(vp_root, *lt, '--gdb', *args, '--simulator', sim, timeout=60)
        passed = record.read_text().split('\n')
        folder = Path(passed[passed.index('--image') + 1]).parent
        check(passed[-11:] == ['--endpoint', str(folder / 'endpoint.txt'), '--set', 'soc.debug0.enabled', 'true',
                               '--set', 'soc.debug0.port', port, '--set', 'soc.debug0.wait_for_client', 'true'],
              f'gdb_presets_{name}: the simulator got {passed}')
        check(rc == 0 and err.splitlines() == [endpoint], f'gdb_presets_{name}: exit {rc}, stderr {err!r}')
        # The console and result line of the plain run.
        check(out == plain_out, f'gdb_presets_{name}: stdout differs from the plain run\n{out!r}\n{plain_out!r}')
        print(f'VP_GDB_PASS presets_{name}', flush=True)
    # With --verbose the simulator's own messages are shown, and its endpoint-like lines on both streams
    # (one split across them, which the shown log joins) show as GDB-ENDPOINT: the runner's line is the
    # only one that holds GDB_ENDPOINT.
    sim, _ = fake_debug_simulator(scratch, 'verbose', stdout_pieces=('GDB_ENDPOINT 127.0.0.1:9998\n', 'GDB_END'),
                                  stderr=('POINT 127.0.0.1:9997', 'kalam-vp-sim: a note', ENDPOINT,
                                          'kalam-vp-sim: GDB_ENDPOINT 127.0.0.1:9999'))
    rc, out, err = runner(vp_root, *lt, '--gdb', '--verbose', '--simulator', sim, timeout=60)
    check(rc == 0 and err.count('GDB_ENDPOINT') == 1 and err.startswith(ENDPOINT + '\n') and 'a note' in err
          and err.count('GDB-ENDPOINT') == 4 and 'GDB_ENDPOINT' not in out and out == plain_out,
          f'gdb_verbose_one_endpoint: exit {rc}\n{out}\n{err!r}')
    print('VP_GDB_PASS verbose_one_endpoint', flush=True)
    # The same on failure, with no file: the error shows the simulator's messages, or its result, and
    # none of it holds GDB_ENDPOINT. A refusal reason, a run failure, an unexpected status, and a
    # failed result whose detail and rung names hold the token.
    spoof = ('kalam-vp-sim: GDB_ENDPOINT 127.0.0.1:9999', 'GDB_ENDPOINT 127.0.0.1:9998')
    for name, kind, verbose, marker in (
        ('refused', {'status': 3, 'stderr': spoof + ('kalam-vp-sim: refused: GDB_ENDPOINT 127.0.0.1:1',)}, (),
         'kalam-vp: REFUSED the platform did not admit the configuration: GDB-ENDPOINT 127.0.0.1:1'),
        ('failed', {'status': 4, 'stderr': spoof + ('kalam-vp-sim: failed: GDB_ENDPOINT 127.0.0.1:2',)},
         ('--verbose',), 'kalam-vp: ERROR GDB-ENDPOINT 127.0.0.1:2'),
        ('status', {'status': 5, 'stderr': spoof, 'stdout_pieces': ('GDB_ENDPOINT 127.0.0.1:9997\n',)}, (),
         'kalam-vp: ERROR the simulator stopped with status 5'),
        ('result', {'endpoint': ENDPOINT_FILE, 'stderr': spoof, 'result': 'rung.GDB_ENDPOINT=127.0.0.1:3\n'
                    'completion=failed\ncycles=5\ninstret=4\ndetail=GDB_ENDPOINT 127.0.0.1:4\n'}, ('--verbose',),
         'kalam-vp: ERROR GDB-ENDPOINT 127.0.0.1:4'),
    ):
        kind.setdefault('endpoint', None)
        sim, _ = fake_debug_simulator(scratch, f'shown-{name}', **kind)
        rc, out, err = runner(vp_root, *lt, '--gdb', *verbose, '--simulator', sim, timeout=60)
        records = err.count('GDB_ENDPOINT') + out.count('GDB_ENDPOINT')
        check(rc in (2, 4) and marker in out + err and records == (1 if name == 'result' else 0)
              and (name != 'result' or err.startswith(ENDPOINT + '\n')) and 'Traceback' not in err,
              f'gdb_shown_{name}: exit {rc}, {records} GDB_ENDPOINT\n{out}\n{err!r}')
        print(f'VP_GDB_PASS shown_{name}', flush=True)

    # (a) A valid file: the endpoint line arrives while the simulator still waits for a debugger, also
    # when the simulator has closed its stdout and stderr before writing the file.
    for name, closed in (('live', False), ('endpoint_after_output_closed', True)):
        go = scratch / f'gdb-{name}.go'
        sim, record = fake_debug_simulator(scratch, name.replace('_', '-'), go=go, close_output=closed)
        process, first = live_runner(vp_root, *lt, '--gdb', '--simulator', sim)
        waiting = process.poll() is None and not gone(record)
        go.touch()
        out, err = communicate(process)
        check(first == ENDPOINT and waiting and process.returncode == 0 and out.decode() == plain_out,
              f'gdb_{name}: first stderr line {first!r}, waiting {waiting}, exit {process.returncode}\n{out!r}\n{err!r}')
        print(f'VP_GDB_PASS {name}', flush=True)
    # The console is the firmware's own channel: the line there is console output.
    sim, _ = fake_debug_simulator(scratch, 'endpoint-in-console', console=ENDPOINT.encode() + b'\n')
    rc, out, err = runner(vp_root, *lt, '--gdb', '--simulator', sim, timeout=60)
    check(rc == 0 and out.startswith(ENDPOINT + '\n') and 'kalam-vp: PASS' in out and err == ENDPOINT + '\n',
          f'gdb_endpoint_in_console: exit {rc}\n{out}\n{err!r}')
    print('VP_GDB_PASS endpoint_in_console', flush=True)

    # (c) No file. A simulator that finishes without writing it is an error whatever its result, and an
    # endpoint record on its stdout or stderr does not stand in for the file.
    for name, kind in (('pass', {}), ('fail', {'result': FAILED}),
                       ('streams_only', {'stdout_pieces': (ENDPOINT + '\n',), 'stderr': (ENDPOINT,)})):
        sim, _ = fake_debug_simulator(scratch, f'no-endpoint-{name}', endpoint=None, **kind)
        rc, out, err = runner(vp_root, *lt, '--gdb', '--verbose', '--simulator', sim, timeout=60)
        check(rc == 4 and 'kalam-vp: ERROR the simulator finished without reporting a debugger endpoint' in err
              and 'kalam-vp: PASS' not in out and 'kalam-vp: FAIL' not in out and 'GDB_ENDPOINT' not in err
              and 'Traceback' not in err, f'gdb_no_endpoint_{name}: exit {rc}\n{out}\n{err}')
        print(f'VP_GDB_PASS no_endpoint_{name}', flush=True)

    # (b) An invalid file ends the run at once while the simulator still waits, with --verbose too: an
    # error that names no endpoint line, the simulator and the helper in its process group stopped.
    malformed = 'kalam-vp: ERROR the simulator wrote a malformed debugger endpoint file'
    for name, content, args, marker in (
        ('empty', b'', (), malformed),
        ('no_newline', b'127.0.0.1:4242', (), malformed),
        ('two_lines', b'127.0.0.1:4242\n127.0.0.1:4242\n', (), malformed),
        ('wrong_host', b'0.0.0.0:4242\n', (), malformed),
        ('port_zero', b'127.0.0.1:0\n', (), malformed),
        ('port_65536', b'127.0.0.1:65536\n', (), 'endpoint 127.0.0.1:65536, not a port number'),
        ('non_digits', b'127.0.0.1:42x2\n', (), malformed),
        ('trailing', b'127.0.0.1:4242\n\0', (), malformed),
        ('wrong_port', b'127.0.0.1:4444\n', ('--gdb-port', '3333'), 'endpoint 127.0.0.1:4444, not the port 3333 asked for'),
        ('leading_zero', b'127.0.0.1:04242\n', (), malformed),
        ('crlf', b'127.0.0.1:4242\r\n', (), malformed),
        ('record', ENDPOINT.encode() + b'\n', (), malformed),
        ('too_long', b'127.0.0.1:4242' + b' ' * 100 + b'\n', (), malformed),
        ('directory', 'directory', (), 'kalam-vp: ERROR the debugger endpoint file is not a regular file'),
        ('fifo_with_a_line', ('fifo', ENDPOINT_FILE), (),
         'kalam-vp: ERROR the debugger endpoint file is not a regular file'),
        ('fifo_empty', ('fifo', b''), (), 'kalam-vp: ERROR the debugger endpoint file is not a regular file'),
        ('symlink', ('symlink', ENDPOINT_FILE), (),
         'kalam-vp: ERROR the debugger endpoint file is a symbolic link, not a regular file'),
    ):
        sim, record = fake_debug_simulator(scratch, f'file-{name}', endpoint=content, go=never, helper_seconds=60,
                                           helper_ignores_term=False)
        code, out, err, took = bounded_run(vp_root, 10, *lt, '--gdb', *args, '--verbose', '--simulator', sim)
        left = left_behind(record)
        check(code is not None, f'gdb_endpoint_file_{name}: still running after {took:.0f} s\n{out}\n{err!r}')
        check(code == 4 and marker in err and 'GDB_ENDPOINT' not in err + out and 'PASS' not in out
              and 'Traceback' not in err and not left and took < 3,
              f'gdb_endpoint_file_{name}: exit {code}, left behind {left}, {took:.1f} s\n{out}\n{err!r}')
        print(f'VP_GDB_PASS endpoint_file_{name}', flush=True)
    # One that ignores SIGTERM is killed with its group after the grace period, not left behind.
    sim, record = fake_debug_simulator(scratch, 'file-stubborn', endpoint=b'127.0.0.1:4444\n', go=never,
                                       ignore_term=True)
    code, out, err, took = bounded_run(vp_root, 20, *lt, '--gdb', '--gdb-port', '3333', '--simulator', sim)
    left = left_behind(record)
    check(code == 4 and 'not the port 3333 asked for' in err and not left and 4.5 <= took < 10,
          f'gdb_endpoint_file_stubborn: exit {code}, left behind {left}, {took:.1f} s\n{out}\n{err!r}')
    print('VP_GDB_PASS endpoint_file_stubborn', flush=True)

    # (c) No file while the simulator runs on, its stdout and stderr closed: an error once the
    # readiness bound has passed, and nothing left running.
    ready = int(re.search(r'^READY_SECONDS = (\d+)$', (vp_root / 'vp/kalam_vp.py').read_text(), re.M)[1])
    sim, record = fake_debug_simulator(scratch, 'never-written', endpoint=None, go=never, close_output=True)
    code, out, err, took = bounded_run(vp_root, ready + 10, *lt, '--gdb', '--verbose', '--simulator', sim)
    left = left_behind(record)
    check(code is not None, f'gdb_endpoint_never_written: still running after {took:.0f} s\n{out}\n{err!r}')
    check(code == 4 and f'kalam-vp: ERROR the simulator did not report a debugger endpoint within {ready} s' in err
          and 'GDB_ENDPOINT' not in err + out and 'Traceback' not in err and not left and ready <= took < ready + 3,
          f'gdb_endpoint_never_written: exit {code}, left behind {left}, {took:.1f} s\n{out}\n{err!r}')
    print(f'VP_GDB_PASS endpoint_never_written {took:.1f} s', flush=True)

    # The platform's refusals before any endpoint (an occupied port, a build without the GDB server)
    # are refusals; a debugger's kill is the simulator's failure, never a pass.
    sim, _ = fake_debug_simulator(scratch, 'busy', endpoint=None, status=3,
                                  stderr=('kalam-vp-sim: refused: soc.debug0.port 3333 is in use',))
    expect('gdb_port_in_use', vp_root, 2, 'kalam-vp: REFUSED the platform did not admit the configuration: '
           'soc.debug0.port 3333 is in use', *lt, '--gdb', '--gdb-port', '3333', '--simulator', sim)
    print('VP_GDB_PASS port_in_use_refused', flush=True)
    sim, _ = fake_debug_simulator(scratch, 'no-server', endpoint=None, status=3,
                                  stderr=('kalam-vp-sim: refused: unconsumed platform preset: soc.debug0.enabled',))
    expect('gdb_not_built', vp_root, 2, 'kalam-vp: REFUSED (this simulator was built without the GDB server)',
           *lt, '--gdb', '--simulator', sim)
    print('VP_GDB_PASS not_built_refused', flush=True)
    sim, _ = fake_debug_simulator(scratch, 'killed', status=4, stderr_after=('kalam-vp-sim: failed: debugger killed the run',))
    rc, out, err = runner(vp_root, *lt, '--gdb', '--simulator', sim, timeout=60)
    check(rc == 4 and err == ENDPOINT + '\nkalam-vp: ERROR debugger killed the run\n' and 'PASS' not in out,
          f'gdb_killed: exit {rc}\n{out}\n{err!r}')
    print('VP_GDB_PASS kill_is_error', flush=True)

    # A simulator that finishes but leaves something in its process group holding its output open: the
    # runner reads on for the grace period only, then stops what is left; the helper would live 15 s.
    sim, record = fake_debug_simulator(scratch, 'leftover', helper_seconds=15, helper_ignores_term=False)
    started = time.monotonic()
    rc, out, err = runner(vp_root, *lt, '--gdb', '--simulator', sim, timeout=60)
    took = time.monotonic() - started
    left = left_behind(record)
    check(rc == 0 and out == plain_out and err == ENDPOINT + '\n' and not left and took < 12,
          f'gdb_leftover_holds_output: exit {rc}, left behind {left}, {took:.1f} s\n{out}\n{err!r}')
    print('VP_GDB_PASS leftover_holds_output', flush=True)

    # Ctrl-C in the runner's terminal (SIGINT to its process group) and SIGTERM to the runner, after the
    # endpoint line, stop the waiting simulator's whole process group and reap it. A simulator that
    # ignores SIGTERM, or one that ends at once but leaves a helper that ignores it, is killed with its
    # group after the grace period, and a second Ctrl-C during that period does not cut the cleanup short.
    for name, signals, ignore_term, helper in (('ctrl_c', ('group',), False, 0), ('sigterm', ('pid',), False, 0),
                                               ('stubborn', ('group',), True, 0), ('helper', ('group',), False, 120),
                                               ('second_ctrl_c', ('group', 'group'), True, 0)):
        sim, record = fake_debug_simulator(scratch, f'cancel-{name}', go=never, ignore_term=ignore_term,
                                           helper_seconds=helper)
        process, first = live_runner(vp_root, *lt, '--gdb', '--simulator', sim)
        started = time.monotonic()
        for number, how in enumerate(signals):
            if number:
                time.sleep(0.25)
            try:
                if how == 'group':
                    os.killpg(process.pid, signal.SIGINT)
                else:
                    process.send_signal(signal.SIGTERM)
            except ProcessLookupError:
                pass
        out, err = communicate(process)
        took = time.monotonic() - started
        left = left_behind(record)
        check(first == ENDPOINT and process.returncode == 4 and b'kalam-vp: ERROR the run was cancelled' in err
              and b'Traceback' not in err and not left and (took >= 4.5 if ignore_term or helper else took < 4.5),
              f'gdb_cancel_{name}: first {first!r}, exit {process.returncode}, left behind {left}, '
              f'{took:.1f} s\n{out!r}\n{err!r}')
        print(f'VP_GDB_PASS cancel_{name}', flush=True)
    # Ctrl-C while the runner still waits for the endpoint file stops the simulator the same way.
    sim, record = fake_debug_simulator(scratch, 'cancel-before-ready', endpoint=None, go=never)
    process = subprocess.Popen([sys.executable, '-I', '-B', str(vp_root / 'vp/kalam_vp.py'), *map(str, lt), '--gdb',
                                '--simulator', str(sim)], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               start_new_session=True)
    deadline = time.monotonic() + 30
    while not Path(f'{record}.pid').exists() and time.monotonic() < deadline:
        time.sleep(0.02)
    started = time.monotonic()
    os.killpg(process.pid, signal.SIGINT)
    out, err = communicate(process)
    took = time.monotonic() - started
    left = left_behind(record)
    check(process.returncode == 4 and err == b'kalam-vp: ERROR the run was cancelled\n' and not left and took < 4.5,
          f'gdb_cancel_before_ready: exit {process.returncode}, left behind {left}, {took:.1f} s\n{out!r}\n{err!r}')
    print('VP_GDB_PASS cancel_before_ready', flush=True)
    # A runner started with Ctrl-C ignored, as a script's background job is, keeps ignoring it.
    go = scratch / 'gdb-ignored.go'
    sim, record = fake_debug_simulator(scratch, 'ignored-ctrl-c', go=go)
    process, first = live_runner(vp_root, *lt, '--gdb', '--simulator', sim,
                                 preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_IGN))
    os.killpg(process.pid, signal.SIGINT)
    time.sleep(0.5)
    running = process.poll() is None and not gone(record)
    go.touch()
    out, err = communicate(process)
    check(first == ENDPOINT and running and process.returncode == 0 and out.decode() == plain_out,
          f'gdb_ignored_ctrl_c: running {running}, exit {process.returncode}\n{out!r}\n{err!r}')
    print('VP_GDB_PASS ignored_ctrl_c', flush=True)

    # A runner killed outright cannot stop the simulator itself; the system ends it with the runner.
    sim, record = fake_debug_simulator(scratch, 'runner-killed', go=never)
    process, first = live_runner(vp_root, *lt, '--gdb', '--simulator', sim)
    process.send_signal(signal.SIGKILL)
    communicate(process)
    deadline = time.monotonic() + 10
    while not gone(record) and time.monotonic() < deadline:
        time.sleep(0.05)
    killed_ok = first == ENDPOINT and gone(record)
    # A runner killed outright cannot remove its own run folder; the check does.
    passed = record.read_text().split('\n')
    shutil.rmtree(Path(passed[passed.index('--image') + 1]).parent, ignore_errors=True)
    check(killed_ok, f'gdb_runner_killed: first {first!r}, simulator gone {gone(record)}')
    print('VP_GDB_PASS runner_killed', flush=True)


def halt_cases(vp_root, build, images):
    """On the real platform: each halting program ends HALT, exit 6, at its halt_at pc, UT and LT."""
    simulator = build / 'vp' / 'kalam-vp-sim'
    for name, (cause, _) in HALT_DEMOS.items():
        elf = images / f'{name}.elf'
        symbols = subprocess.run([str(NM), str(elf)], capture_output=True, text=True, check=True).stdout
        pc = int(re.search(r'^([0-9a-f]+) T halt_at$', symbols, re.M)[1], 16)
        for preset in ('lt', 'ut'):
            label = f'halt_{preset}_{cause}'
            rc, out, err = runner(vp_root, 'run', elf, '--preset', preset, '--simulator', simulator)
            if rc == 4 and 'parked during a plain run' in out + err:
                print('VP_HALT_PLATFORM_PENDING the platform in this build reports no CPU halt yet; '
                      'real-platform halt runs not checked', flush=True)
                return False
            check(rc == 6, f'{label}: expected exit 6, got {rc}\n{out}\n{err}')
            line = result_line(out)
            _, instret = check_result(label, line, 'HALT', preset)
            want = f'kalam-vp: HALT cause={cause} pc=0x{pc:08x} instret={instret} preset={preset} '
            check(line.startswith(want), f'{label}: expected {want!r}…, got {line}')
            print(f'VP_OUTCOME_PASS {label} pc=0x{pc:08x} instret={instret}', flush=True)
    return True


def gdb_platform_cases(vp_root, build, scratch):
    """On the real platform, with managed GDB: counters built with -g -Og, attached through --gdb at UT
    and LT, stops at main, steps, reads registers and memory; after detach the run's console and result
    line are the plain run's, and a kill ends in ERROR. The simulator's own output, printed with
    --verbose, never holds GDB_ENDPOINT. The simulator writes its endpoint file whole and refuses
    --endpoint without its GDB server, the server without --endpoint, and a file it cannot write. A
    fixed port in use is refused."""
    env = {k: v for k, v in os.environ.items() if not k.startswith('MAKE') and k != 'RISCV_TOOLS'}
    made = subprocess.run([str(MAKE), '-C', str(scratch / 'fw'), f'BUILD={scratch / "fw-debug"}', 'DEMOS=counters',
                           'EXTRA_CFLAGS=-g -Og'], capture_output=True, text=True, env=env)
    check(made.returncode == 0, f'debug firmware build failed\n{made.stdout}{made.stderr}')
    elf = scratch / 'fw-debug' / 'counters.elf'
    # The first two IMEM words, as GDB must read them back (it labels the address with a symbol
    # when the ELF has one: 0x0 <_start>:).
    first_words = [int.from_bytes((scratch / 'fw-debug' / 'counters.bin').read_bytes()[i:i + 4], 'little')
                   for i in (0, 4)]
    memory_read = re.compile(r'^0x0(?: <[^>]*>)?:\s+0x{:08x}\s+0x{:08x}\s*$'.format(*first_words), re.M)
    simulator = build / 'vp' / 'kalam-vp-sim'
    for preset in ('ut', 'lt'):
        rc, plain, err = runner(vp_root, 'run', elf, '--preset', preset, '--simulator', simulator, timeout=300)
        check(rc == 0, f'gdb_platform_{preset}: the plain run of the -g -Og build failed: exit {rc}\n{plain}\n{err}')
        for ending, want in (('detach', 0), ('kill', 4)):
            label = f'gdb_platform_{preset}_{ending}'
            started = time.monotonic()
            process, first = live_runner(vp_root, 'run', elf, '--preset', preset, '--gdb', '--verbose',
                                         '--simulator', simulator)
            ready = time.monotonic() - started
            if first.startswith('kalam-vp: REFUSED') and 'soc.debug0' in first:
                communicate(process)
                print('VP_GDB_PLATFORM_PENDING this build has no GDB server; real attached runs not checked', flush=True)
                return False
            endpoint = GDB_ENDPOINT.fullmatch(first)
            if endpoint is None:
                process.kill()
                out, err = communicate(process)
                raise CheckFailed(f'{label}: first stderr line {first!r}\n{out!r}\n{err!r}')
            try:
                gdb = subprocess.run([str(GDB), '-nx', '-batch', '-ex', 'set confirm off',
                                      '-ex', f'target remote 127.0.0.1:{endpoint[1]}', '-ex', 'break main',
                                      '-ex', 'continue', '-ex', 'next', '-ex', 'info registers pc', '-ex', 'x/2xw 0',
                                      '-ex', ending, str(elf)], capture_output=True, text=True, timeout=120)
            except subprocess.TimeoutExpired:
                gdb = None
            out, err = communicate(process)
            check(gdb is not None, f'{label}: GDB did not finish within 120 s\n{out!r}\n{err!r}')
            said = gdb.stdout + gdb.stderr
            check(re.search(r'Breakpoint 1, main \(\)', said) and re.search(r'^pc\s+0x[0-9a-f]+', said, re.M)
                  and memory_read.search(said),
                  f'{label}: GDB did not stop at main, step and read pc and memory\n{said}')
            check(process.returncode == want, f'{label}: expected exit {want}, got {process.returncode}\n{out!r}\n{err!r}')
            # After the runner's endpoint line: the simulator's own messages, and no GDB_ENDPOINT in them.
            check(b'soc.imem.abstraction' in err and b'GDB_ENDPOINT' not in out + err,
                  f'{label}: the simulator\'s output, printed with --verbose\n{out!r}\n{err!r}')
            if ending == 'detach':
                check(out.decode() == plain, f'{label}: stdout differs from the plain run\n{out!r}\n{plain!r}')
            else:
                check(b'PASS' not in out and b'kalam-vp: ERROR' in err, f'{label}: a kill must be an error\n{out!r}\n{err!r}')
            print(f'VP_GDB_PASS {label} {endpoint[0]} after {ready:.1f} s', flush=True)
    simulator_endpoint_cases(simulator, elf, scratch / 'endpoint-direct')
    # A fixed port: the second run on it is refused while the first one waits there.
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        port = probe.getsockname()[1]
    first_run, first = live_runner(vp_root, 'run', elf, '--preset', 'lt', '--gdb', '--gdb-port', port,
                                   '--simulator', simulator)
    try:
        check(first == f'GDB_ENDPOINT 127.0.0.1:{port}', f'gdb_platform_fixed_port: first stderr line {first!r}')
        rc, out, err = runner(vp_root, 'run', elf, '--preset', 'lt', '--gdb', '--gdb-port', port,
                              '--simulator', simulator, timeout=120)
        check(rc == 2 and f'soc.debug0.port {port} is in use' in err, f'gdb_platform_port_in_use: exit {rc}\n{err}')
    finally:
        os.killpg(first_run.pid, signal.SIGINT)
        communicate(first_run)
    print(f'VP_GDB_PASS platform_port_in_use port={port}', flush=True)
    return True


def simulator_endpoint_cases(simulator, elf, scratch):
    """kalam-vp-sim itself: --endpoint is refused without the GDB server and required with it; a file it
    cannot write refuses the run, leaves nothing behind and touches no file it did not create (a
    FILE.tmp already there keeps its bytes); the file holds exactly one line 127.0.0.1:<port>, no
    staging file is left, and nothing on stdout or stderr names the endpoint."""
    scratch.mkdir()
    image = scratch / 'image.txt'
    image.write_text('00000000 0000006f\n')  # jal x0, 0; the run stops before it, at the attach stop
    base = [str(simulator), '--rung', 'lt', '--budget', '1000', '--image', str(image),
            '--console', str(scratch / 'console.bin'), '--result', str(scratch / 'result.txt')]
    server = ['--set', 'soc.debug0.enabled', 'true']
    (scratch / 'taken').mkdir()
    (scratch / 'taken' / 'kept').touch()
    sentinel = b'not the simulator\'s file\n'
    (scratch / 'taken.tmp').write_bytes(sentinel)
    for name, args, marker in (
        ('server_without_endpoint', server, 'refused: the GDB server needs --endpoint FILE'),
        ('endpoint_without_server', ['--endpoint', str(scratch / 'unused.txt')], 'refused: --endpoint needs the GDB server'),
        ('endpoint_is_a_folder', server + ['--endpoint', str(scratch / 'taken')],
         f'refused: cannot write the debugger endpoint file {scratch / "taken"}'),
        ('endpoint_folder_missing', server + ['--endpoint', str(scratch / 'missing' / 'endpoint.txt')],
         'refused: cannot write the debugger endpoint file'),
    ):
        made = subprocess.run(base + args, capture_output=True, text=True, timeout=120)
        check(made.returncode == 3 and marker in made.stderr and 'GDB_ENDPOINT' not in made.stdout + made.stderr,
              f'gdb_simulator_{name}: exit {made.returncode}\n{made.stdout}{made.stderr}')
        print(f'VP_GDB_PASS simulator_{name}', flush=True)
    left = sorted(str(path.relative_to(scratch)) for path in scratch.rglob('*'))
    check(left == ['console.bin', 'image.txt', 'taken', 'taken.tmp', 'taken/kept']
          and (scratch / 'taken.tmp').read_bytes() == sentinel,
          f'gdb_simulator_refusals: left {left}, taken.tmp holds {(scratch / "taken.tmp").read_bytes()!r}'
          if (scratch / 'taken.tmp').exists() else f'gdb_simulator_refusals: left {left}, taken.tmp removed')
    endpoint = scratch / 'endpoint.txt'
    started = time.monotonic()
    process = subprocess.Popen(base + server + ['--endpoint', str(endpoint)], stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, start_new_session=True)
    try:
        while not endpoint.exists() and process.poll() is None and time.monotonic() < started + 60:
            time.sleep(0.02)
        content = endpoint.read_bytes() if endpoint.exists() else b''
        ready = time.monotonic() - started
        temporary = [path.name for path in scratch.iterdir() if path.name.startswith('endpoint.txt.')]
        written = re.fullmatch(rb'127\.0\.0\.1:([1-9][0-9]{0,4})\n', content)
        check(written and int(written[1]) <= 65535 and not temporary,
              f'gdb_simulator_endpoint_file: {content!r}, staging files left {temporary}')
        gdb = subprocess.run([str(GDB), '-nx', '-batch', '-ex', 'set confirm off',
                              '-ex', f'target remote 127.0.0.1:{written[1].decode()}', '-ex', 'kill', str(elf)],
                             capture_output=True, text=True, timeout=120)
        out, err = process.communicate(timeout=60)
    finally:
        if process.poll() is None:
            os.killpg(process.pid, signal.SIGKILL)
            process.communicate()
    check(process.returncode == 4 and b'debugger killed the run' in err and b'soc.imem.abstraction' in out + err
          and b'GDB_ENDPOINT' not in out + err,
          f'gdb_simulator_endpoint_file: exit {process.returncode}\n{gdb.stdout}{gdb.stderr}\n{out!r}\n{err!r}')
    print(f'VP_GDB_PASS simulator_endpoint_file {content!r} after {ready:.1f} s', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--build', type=Path, required=True, help='configured project build directory')
    parser.add_argument('--scratch', type=Path, required=True, help='empty or absent scratch directory')
    parser.add_argument('--vp-root', type=Path, default=ROOT, help='tree holding vp/, configs/ and spec/')
    args = parser.parse_args()
    scratch, vp_root = args.scratch.resolve(), args.vp_root.resolve()
    if scratch.exists() and any(scratch.iterdir()):
        raise SystemExit(f'{scratch} is not empty')
    scratch.mkdir(parents=True, exist_ok=True)
    try:
        refusal_cases(vp_root, scratch)
        preset_cases(vp_root, scratch)
        images = build_firmware(scratch)
        loader_matches_objcopy(vp_root, images)
        gdb_cases(vp_root, scratch, images / 'counters.elf')
        run_cases(vp_root, args.build.resolve(), images, scratch)
        views_on_platform = view_cases(vp_root, scratch, args.build.resolve(), images)
        halt_on_platform = halt_cases(vp_root, args.build.resolve(), images)
        gdb_on_platform = gdb_platform_cases(vp_root, args.build.resolve(), scratch)
    except CheckFailed as failure:
        print(f'VP_CHECK_FAILED {failure}', flush=True)
        return 1
    # Said in the pass line itself, so a pass without the real-platform view runs is never mistaken for one with them.
    pending = ('' if views_on_platform else ' views_on_platform=PENDING') + \
              ('' if halt_on_platform else ' halt_on_platform=PENDING') + \
              ('' if gdb_on_platform else ' gdb_on_platform=PENDING')
    print('VP_CHECKS_PASS' + pending, flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
