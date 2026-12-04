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
presets, and ELF files that cannot run on Kalam-SoC (Spec v1.2 MAP-04, MAP-05, MAP-07, MEM-04).

Run with the managed Python, after configuring the project build (docs/GETTING_STARTED.md):
    python3 -I -B tests/vp/run_checks.py --build <configured build dir> --scratch <empty dir>
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
HOME = Path.home()
MAKE = HOME / 'Crucible/tools/make/4.4.1/tool_bin/make'
OBJCOPY = HOME / 'Crucible/tools/riscv-none-elf-gcc/14.2.0/tool_bin/riscv-none-elf-objcopy'
NM = HOME / 'Crucible/tools/riscv-none-elf-gcc/14.2.0/tool_bin/riscv-none-elf-nm'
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


def runner(vp_root, *args, cwd=None):
    result = subprocess.run([sys.executable, '-I', '-B', str(vp_root / 'vp/kalam_vp.py'), *map(str, args)],
                            capture_output=True, cwd=cwd)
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
                     ('views.br_cmp=shadow',), ('views.alu_adder=shadow', 'views.br_cmp=shadow')):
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
    for name, sets, used in (('model', (), ''), ('views', ('views.alu_adder=rtl',), 'view.alu_adder=rtl\n')):
        sim, _ = fake_simulator(scratch, f'halt-{name}', halted + used, console=b'C=1\n')
        rc, out, err = runner(vp_root, 'run', counters, '--preset', 'lt', *[a for v in sets for a in ('--set', v)],
                              '--simulator', sim)
        check(rc == 6, f'halt_{name}: expected exit 6, got {rc}\n{out}\n{err}')
        line = result_line(out)
        check(line.startswith('kalam-vp: HALT cause=ecall pc=0x00000010 instret=4 preset=lt '
                                          '(loosely timed) cycles=7 instret=4 components: ') and
              out.startswith('C=1\n') and (line.endswith(' views: alu_adder=rtl') if sets else ' views:' not in line),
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
        run_cases(vp_root, args.build.resolve(), images, scratch)
        views_on_platform = view_cases(vp_root, scratch, args.build.resolve(), images)
        halt_on_platform = halt_cases(vp_root, args.build.resolve(), images)
    except CheckFailed as failure:
        print(f'VP_CHECK_FAILED {failure}', flush=True)
        return 1
    # Said in the pass line itself, so a pass without the real-platform view runs is never mistaken for one with them.
    pending = ('' if views_on_platform else ' views_on_platform=PENDING') + \
              ('' if halt_on_platform else ' halt_on_platform=PENDING')
    print('VP_CHECKS_PASS' + pending, flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
