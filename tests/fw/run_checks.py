#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_checks.py
# Created     : 2026-11-26
# Description : Build the firmware with the managed tools and prove its layout.
# =============================================================================
"""Build the Kalam-SoC firmware with the managed tools and prove its layout.

Spec v1.2.1 MAP-04, MAP-05, MAP-07, SIM-01 and CORE-09/12; SWIG v1.2 sections 2, 3 and 11.
Run with the managed Python:  python3 -I -B tests/fw/run_checks.py --build-dir <empty dir>
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
HOME = Path.home()
MAKE = HOME / 'Crucible/tools/make/4.4.1/tool_bin/make'
RISCV_TOOLS = HOME / 'Crucible/tools/riscv-none-elf-gcc/14.2.0/tool_bin'
READELF = RISCV_TOOLS / 'riscv-none-elf-readelf'
OBJDUMP = RISCV_TOOLS / 'riscv-none-elf-objdump'
NM = RISCV_TOOLS / 'riscv-none-elf-nm'
DEMOS = ('blink', 'counters', 'toggle', 'button_counter', 'registers', 'week1_arith')
FW_SOURCES = ('Makefile', 'link.ld', 'layout.ld.in', 'crt0.S') + tuple(f'demos/{name}.c' for name in DEMOS)

# The 37 RV32I instructions plus FENCE, ECALL and EBREAK (Spec v1.2.1 CORE-03, CORE-08, CORE-12),
# as objdump prints them with -M no-aliases. ECALL and EBREAK are legal encodings that halt the
# core (CORE-09), so firmware must never contain them (SWIG v1.2 section 11, rule 6).
RV32I = {
    'lui', 'auipc', 'jal', 'jalr', 'beq', 'bne', 'blt', 'bge', 'bltu', 'bgeu',
    'lb', 'lh', 'lw', 'lbu', 'lhu', 'sb', 'sh', 'sw',
    'addi', 'slti', 'sltiu', 'xori', 'ori', 'andi', 'slli', 'srli', 'srai',
    'add', 'sub', 'sll', 'slt', 'sltu', 'xor', 'srl', 'sra', 'or', 'and', 'fence',
}
HALTING = {'ecall', 'ebreak'}


class CheckError(AssertionError):
    pass


def check(condition, message):
    if not condition:
        raise CheckError(message)


def run(args, *, cwd=ROOT, env=None):
    return subprocess.run([str(a) for a in args], cwd=cwd, env=env, text=True, capture_output=True)


def make(fw, build, *extra, env=None):
    return run([MAKE, '-C', fw, f'BUILD={build}', *extra], env=env)


def clean_env():
    env = {k: v for k, v in os.environ.items() if not k.startswith(('MAKE', 'GNUMAKE'))}
    env.pop('RISCV_TOOLS', None)
    return env


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def header_layout(fw):
    """Read the sizes and addresses the firmware must honour from the generated kalam.h."""
    text = (fw / 'kalam.h').read_text()
    values = {}
    for name in ('IMEM_BASE', 'IMEM_BYTES', 'DMEM_BASE', 'DMEM_BYTES', 'SOC_SIMCTL0_EXIT_ADDR'):
        found = re.findall(rf'^#define {name} (0x[0-9a-fA-F]+)u$', text, re.M)
        check(len(found) == 1, f'kalam.h: {name} defined {len(found)} times')
        values[name] = int(found[0], 16)
    return values


def sections(elf):
    out = run([READELF, '-W', '-S', elf]).stdout
    rows = {}
    for match in re.finditer(r'\]\s+(\S+)\s+(\S+)\s+([0-9a-f]{8})\s+[0-9a-f]+\s+([0-9a-f]+)\s+\S+\s+([A-Z]*)', out):
        name, kind, addr, size, flags = match.groups()
        rows[name] = dict(type=kind, addr=int(addr, 16), size=int(size, 16), flags=flags)
    check(rows, f'{elf}: no section headers parsed')
    return rows


def segments(elf):
    out = run([READELF, '-W', '-l', elf]).stdout
    return [dict(vaddr=int(v, 16), filesz=int(f, 16), memsz=int(m, 16))
            for v, f, m in re.findall(r'^\s+LOAD\s+0x[0-9a-f]+ 0x([0-9a-f]+) 0x[0-9a-f]+ 0x([0-9a-f]+) 0x([0-9a-f]+)',
                                      out, re.M)]


def symbols(elf):
    out = run([NM, elf]).stdout
    return {name: int(value, 16) for value, _, name in re.findall(r'^([0-9a-f]+) (\S) (\S+)$', out, re.M)}


def disassembly(elf):
    out = run([OBJDUMP, '-d', '-M', 'no-aliases', elf]).stdout
    return [(int(a, 16), raw, mnemonic, operands.split('#')[0].strip())
            for a, raw, mnemonic, operands in re.findall(r'^\s+([0-9a-f]+):\s+([0-9a-f]+)\s+(\S+)\s*(.*)$', out, re.M)]


def exit_store_address(code):
    """Return the address of the first word store after _start's call to main (crt0's EXIT write)."""
    for index, (_, _, mnemonic, operands) in enumerate(code):
        if mnemonic == 'jal' and operands.startswith('ra,'):
            lui, store = code[index + 1], code[index + 2]
            check(lui[2] == 'lui', f'crt0: expected lui after the call to main, found {lui[2]}')
            check(store[2] == 'sw', f'crt0: expected sw after lui, found {store[2]}')
            reg, upper = [part.strip() for part in lui[3].split(',')]
            operands = re.fullmatch(r'a0,(-?\d+)\((\w+)\)', store[3])
            check(operands, f'crt0: EXIT must store main\'s return value (a0), found sw {store[3]}')
            offset, base = operands.groups()
            check(base == reg, f'crt0: EXIT store uses {base}, lui set {reg}')
            return ((int(upper, 0) << 12) + int(offset)) & 0xFFFFFFFF
    raise CheckError('crt0: no call to main found')


def check_elf(elf, layout, stack_reserve):
    imem_end = layout['IMEM_BASE'] + layout['IMEM_BYTES']
    dmem_end = layout['DMEM_BASE'] + layout['DMEM_BYTES']
    header = run([READELF, '-h', elf]).stdout
    check('ELF32' in header and 'RISC-V' in header, f'{elf.name}: not a 32-bit RISC-V ELF')
    # e_flags 0: no compressed instructions (RVC), soft-float ilp32, not RVE.
    check(re.search(r'Flags:\s+0x0$', header, re.M), f'{elf.name}: ELF flags are not plain ilp32 without RVC')
    entry = int(re.search(r'Entry point address:\s+0x([0-9a-f]+)', header).group(1), 16)
    check(entry == layout['IMEM_BASE'], f'{elf.name}: entry {entry:#x} is not the reset vector (MAP-04)')

    rows = sections(elf)
    text = rows.get('.text')
    check(text and text['addr'] == layout['IMEM_BASE'], f'{elf.name}: .text does not start at IMEM_BASE')
    check(text['addr'] + text['size'] <= imem_end, f'{elf.name}: .text overflows IMEM ({text["size"]} B)')
    for name, row in rows.items():
        if 'A' not in row['flags'] or row['size'] == 0:
            continue
        if name == '.text':
            continue
        check(name == '.bss' and row['type'] == 'NOBITS',
              f'{elf.name}: unexpected allocated section {name} ({row["type"]}, {row["size"]} B)')
        check(layout['DMEM_BASE'] <= row['addr'] and row['addr'] + row['size'] <= dmem_end,
              f'{elf.name}: .bss outside DMEM')
    bss = rows.get('.bss', dict(size=0))

    loads = segments(elf)
    loaded = [s for s in loads if s['filesz']]
    check(len(loaded) == 1 and loaded[0]['vaddr'] == layout['IMEM_BASE'],
          f'{elf.name}: file-backed load segments must be IMEM only, found {loaded}')
    for segment in loads:
        if segment['vaddr'] >= layout['DMEM_BASE']:
            check(segment['filesz'] == 0, f'{elf.name}: a DMEM segment carries initialised bytes')

    syms = symbols(elf)
    check(syms.get('_start') == layout['IMEM_BASE'], f'{elf.name}: _start is not at the reset vector')
    check(syms.get('__stack_top') == dmem_end, f'{elf.name}: __stack_top is not the top of DMEM')
    check(dmem_end % 16 == 0, f'{elf.name}: stack top is not 16-byte aligned')
    check(dmem_end - layout['DMEM_BASE'] - bss['size'] >= stack_reserve,
          f'{elf.name}: fewer than {stack_reserve} B left for the stack')

    code = disassembly(elf)
    check(code and code[0][0] == layout['IMEM_BASE'], f'{elf.name}: first instruction not at the reset vector')
    check(len(code) > 2 and code[0][2] == 'lui' and code[0][3].startswith('sp,')
          and code[1][2] == 'addi' and code[1][3].startswith('sp,sp,'),
          f'{elf.name}: crt0 must load sp first (lui sp; addi sp,sp)')
    sp = ((int(code[0][3].split(',')[1], 0) << 12) + int(code[1][3].split(',')[2], 0)) & 0xFFFFFFFF
    check(sp == dmem_end, f'{elf.name}: crt0 sets sp to {sp:#x}, the top of DMEM is {dmem_end:#x}')
    for address, raw, mnemonic, _ in code:
        check(len(raw) == 8, f'{elf.name}: {address:#x} is not a 32-bit instruction ({raw})')
        check(address % 4 == 0, f'{elf.name}: instruction at {address:#x} is misaligned')
        check(mnemonic not in HALTING, f'{elf.name}: {mnemonic} at {address:#x} halts the core (CORE-09)')
        check(mnemonic in RV32I, f'{elf.name}: {mnemonic} at {address:#x} is not an RV32I instruction (CORE-12)')
    check(len(code) * 4 == text['size'], f'{elf.name}: .text holds bytes that are not instructions')
    exit_addr = exit_store_address(code)
    check(exit_addr == layout['SOC_SIMCTL0_EXIT_ADDR'],
          f'{elf.name}: crt0 writes {exit_addr:#x}, EXIT is {layout["SOC_SIMCTL0_EXIT_ADDR"]:#x} (SIM-01)')

    attributes = run([READELF, '-A', elf]).stdout
    check(re.search(r'Tag_RISCV_arch: "rv32i2p1"', attributes), f'{elf.name}: arch attribute is not plain rv32i')
    return dict(text=text['size'], bss=bss['size'], instructions=len(code))


def build_tree(fw, build, label):
    result = make(fw, build, 'all', env=clean_env())
    check(result.returncode == 0, f'{label}: build failed\n{result.stdout}{result.stderr}')
    return {name: {ext: sha256(build / f'{name}.{ext}') for ext in ('elf', 'bin')} for name in DEMOS}


def stack_bound(fw, build):
    """Upper bound of each demo's stack: the sum of every function's static frame (no recursion).

    Built with the Makefile's own flags plus -fstack-usage, in a separate directory, so the
    reproducibility builds stay untouched. A dynamic or bounded frame is refused.
    """
    result = make(fw, build, 'all', 'EXTRA_CFLAGS=-fstack-usage', env=clean_env())
    check(result.returncode == 0, f'stack-usage build failed\n{result.stdout}{result.stderr}')
    bounds = {}
    for name in DEMOS:
        rows = re.findall(r'^\S+:(\S+)\t(\d+)\t(\S+)$', (build / 'demos' / f'{name}.su').read_text(), re.M)
        check(rows, f'{name}: no stack-usage rows')
        for function, _, kind in rows:
            check(kind == 'static', f'{name}: {function} has a {kind} stack frame')
        bounds[name] = sum(int(size) for _, size, _ in rows)
    return bounds


def reuse_cases(fw, scratch):
    """Changed build options must reach a build directory that already holds outputs."""
    def has_debug(elf):
        """Debug information for the demo's own C source, not only for crt0.S."""
        return f'demos/{elf.stem}.c' in run([READELF, '--debug-dump=info', elf]).stdout

    # Unchanged options: nothing is rebuilt.
    build = scratch / 'same'
    check(make(fw, build, 'all', env=clean_env()).returncode == 0, 'reuse: first build failed')
    again = make(fw, build, 'all', env=clean_env())
    check(again.returncode == 0 and "Nothing to be done for 'all'" in again.stdout,
          f'reuse_unchanged: an identical second build rebuilt something\n{again.stdout}')
    print('FW_REUSE_PASS unchanged_options_rebuild_nothing', flush=True)

    # A larger stack reserve must reach the link and its ASSERT.
    tree = copy_fw(fw, scratch / 'reserve' / 'fw')
    (tree / 'demos' / 'probe.c').write_text(
        '#include "kalam.h"\nvolatile uint32_t buf[32];\nint main(void){ buf[0] = 1; return (int)buf[0]; }\n')
    build = scratch / 'reserve' / 'build'
    first = make(tree, build, 'DEMOS=probe', 'STACK_RESERVE=64', env=clean_env())
    check(first.returncode == 0, f'reuse_stack_reserve: first build failed\n{first.stdout}{first.stderr}')
    expect_refusal('reuse_stack_reserve', tree, build, 'leaves less than the stack reserve',
                   'DEMOS=probe', 'STACK_RESERVE=160')

    # Added compiler flags must reach every object; removing them must give the plain image back.
    build = scratch / 'flags'
    check(make(fw, build, 'all', env=clean_env()).returncode == 0, 'reuse_flags: plain build failed')
    plain = sha256(build / 'blink.elf')
    check(not has_debug(build / 'blink.elf'), 'reuse_flags: plain build has debug information')
    result = make(fw, build, 'all', 'EXTRA_CFLAGS=-g', env=clean_env())
    check(result.returncode == 0, f'reuse_flags: -g build failed\n{result.stdout}{result.stderr}')
    check(has_debug(build / 'blink.elf') and has_debug(build / 'counters.elf'),
          'reuse_flags: EXTRA_CFLAGS=-g in a reused build directory gave no debug information')
    result = make(fw, build, 'all', env=clean_env())
    check(result.returncode == 0 and not has_debug(build / 'blink.elf') and sha256(build / 'blink.elf') == plain,
          'reuse_flags: dropping -g in a reused build directory did not restore the plain image')
    print('FW_REUSE_PASS extra_cflags_added_and_removed', flush=True)

    # Another tools path rebuilds every object. Here it is the same managed tools spelled through
    # '..'; a symlinked directory cannot be used, because the managed wrappers locate the compiler
    # relative to their own path.
    other = f'{RISCV_TOOLS.parent}/../{RISCV_TOOLS.parent.name}/{RISCV_TOOLS.name}'
    result = make(fw, build, 'all', f'RISCV_TOOLS={other}', env=clean_env())
    check(result.returncode == 0, f'reuse_tools: build failed\n{result.stdout}{result.stderr}')
    for target in ('crt0.o', 'demos/blink.o', 'demos/counters.o', 'blink.elf', 'counters.elf'):
        check(f'-o {build / target}' in result.stdout,
              f'reuse_tools: {target} was not rebuilt with the newly selected tools\n{result.stdout}')
    print('FW_REUSE_PASS tools_path_rebuilds_everything', flush=True)


def copy_fw(fw, destination):
    shutil.copytree(fw, destination, ignore=shutil.ignore_patterns('build'))
    return destination


def expect_refusal(label, fw, build, marker, *extra, env=None):
    result = make(fw, build, *extra, env=env if env is not None else clean_env())
    output = result.stdout + result.stderr
    check(result.returncode != 0, f'{label}: build succeeded but must be refused')
    check(marker in output, f'{label}: refused without the expected message {marker!r}\n{output}')
    print(f'FW_NEGATIVE_PASS {label}', flush=True)


def negative_cases(fw, scratch):
    def with_demo(name, source):
        tree = copy_fw(fw, scratch / name / 'fw')
        (tree / 'demos' / 'probe.c').write_text('#include "kalam.h"\n' + source)
        return tree

    cases = [
        # Only .rodata: the literal is read through a local pointer, so nothing lands in .data.
        ('string_literal', 'int main(void){ const char *p = "hello"; SIM_PUTC = (uint32_t)p[GPIO_IN & 3u]; return 0; }\n',
         'constant data is not allowed'),
        ('const_table', 'static const uint32_t t[4] = {1,2,3,4};\n'
                        'int main(void){ return (int)t[GPIO_IN & 3u]; }\n', 'constant data is not allowed'),
        ('initialised_global', 'uint32_t x = 5;\nint main(void){ return (int)x; }\n',
         'initialised globals are not allowed'),
        ('imem_overflow', 'int main(void){ __asm__ volatile(".rept 300\\n addi x0, x0, 0\\n .endr"); return 0; }\n',
         "will not fit in region `IMEM'"),
        ('stack_reserve', 'volatile uint32_t big[60];\nint main(void){ big[0] = 1; return 0; }\n',
         'leaves less than the stack reserve'),
        # An allocated section the link script does not name must stop the link, not land in IMEM.
        ('orphan_section', '__attribute__((section(".payload"))) volatile uint32_t p;\n'
                           'int main(void){ p = 1; return 0; }\n', "unplaced orphan section `.payload'"),
    ]
    for label, source, marker in cases:
        tree = with_demo(label, source)
        expect_refusal(label, tree, scratch / label / 'build', marker, 'DEMOS=probe')

    # A dense switch must compile to branches, never to a table in constant data (SWIG v1.2
    # section 2): neither a jump table (case bodies with effects) nor a value lookup table.
    for label, body in [
        ('switch_jump_table', 'switch (GPIO_IN & 7u) { case 0: GPIO_OUT = 3; break; case 1: GPIO_OE = 9; break;\n'
                              ' case 2: SIM_PUTC = 4; break; case 3: GPIO_OUT_SET = 7; break; case 4: GPIO_OUT_CLR = 1; break;\n'
                              ' case 5: GPIO_OUT_TGL = 8; break; case 6: SIM_PUTC = 2; break; default: GPIO_OE = 6; }\n'
                              ' return 0;'),
        ('switch_value_table', 'switch (GPIO_IN & 7u) { case 0: return 3; case 1: return 9; case 2: return 4;\n'
                               ' case 3: return 7; case 4: return 1; case 5: return 8; case 6: return 2; default: return 6; }'),
    ]:
        tree = with_demo(label, f'int main(void){{ {body} }}\n')
        result = make(tree, scratch / label / 'build', 'DEMOS=probe', env=clean_env())
        check(result.returncode == 0, f'{label}: build failed\n{result.stdout}{result.stderr}')
        print(f'FW_POSITIVE_PASS {label}', flush=True)

    # Variant memory sizes come from the regenerated kalam.h (MAP-05), never from hand edits.
    for label, name, value, marker in [
        ('imem_256_variant_overflow', 'IMEM_BYTES', 0x100, "will not fit in region `IMEM'"),
        ('imem_2048_illegal', 'IMEM_BYTES', 0x800, 'IMEM_BYTES must be 256, 512 or 1024'),
        ('dmem_384_illegal', 'DMEM_BYTES', 0x180, 'DMEM_BYTES must be a power of two from 256 to 4096'),
    ]:
        tree = copy_fw(fw, scratch / label / 'fw')
        header = tree / 'kalam.h'
        text, count = re.subn(rf'^#define {name} 0x[0-9a-f]+u$', f'#define {name} {value:#010x}u',
                              header.read_text(), flags=re.M)
        check(count == 1, f'{label}: kalam.h anchor for {name} missing')
        header.write_text(text)
        if label.endswith('overflow'):
            (tree / 'demos' / 'probe.c').write_text(
                '#include "kalam.h"\nint main(void){ __asm__ volatile(".rept 70\\n addi x0, x0, 0\\n .endr"); return 0; }\n')
            expect_refusal(label, tree, scratch / label / 'build', marker, 'DEMOS=probe')
        else:
            expect_refusal(label, tree, scratch / label / 'build', marker)

    # Tool pins: anything but the managed GCC 14.2.0 and GNU Make 4.4.1 is refused.
    fake = scratch / 'fake_tools'
    fake.mkdir()
    gcc = fake / 'riscv-none-elf-gcc'
    gcc.write_text('#!/bin/sh\ncase "$1" in -dumpversion) echo 13.2.0;; -dumpmachine) echo riscv-none-elf;; esac\n')
    gcc.chmod(0o755)
    expect_refusal('foreign_gcc', fw, scratch / 'foreign_gcc', 'needs the managed riscv-none-elf-gcc 14.2.0',
                   f'RISCV_TOOLS={fake}')
    expect_refusal('missing_gcc', fw, scratch / 'missing_gcc', 'needs the managed riscv-none-elf-gcc 14.2.0',
                   f'RISCV_TOOLS={scratch / "absent"}')
    expect_refusal('foreign_make', fw, scratch / 'foreign_make', 'needs GNU Make 4.4.1', 'MAKE_VERSION=4.3')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True, help='empty or absent scratch directory')
    parser.add_argument('--fw', type=Path, default=ROOT / 'fw', help='firmware tree to check (default: fw/)')
    parser.add_argument('--stack-reserve', type=int, default=64)
    args = parser.parse_args()
    scratch = args.build_dir.resolve()
    check(not scratch.exists() or not any(scratch.iterdir()), f'{scratch} is not empty')
    scratch.mkdir(parents=True, exist_ok=True)
    fw = args.fw.resolve()

    gcc_version = run([RISCV_TOOLS / 'riscv-none-elf-gcc', '--version']).stdout.splitlines()[0]
    make_version = run([MAKE, '--version']).stdout.splitlines()[0]
    print(f'TOOLS {make_version} | {gcc_version}', flush=True)
    for name in FW_SOURCES + ('kalam.h',):
        print(f'SOURCE {sha256(fw / name)} fw/{name}', flush=True)

    layout = header_layout(fw)
    first = build_tree(fw, scratch / 'build-a', 'build A')
    second = build_tree(copy_fw(fw, scratch / 'elsewhere' / 'fw'), scratch / 'build-b', 'build B')
    check(first == second, f'builds from two paths differ:\n{first}\n{second}')
    print('FW_REPRODUCIBLE_PASS', ' '.join(f'{n}.elf={first[n]["elf"][:16]}' for n in DEMOS), flush=True)

    stacks = stack_bound(fw, scratch / 'build-stack')
    for name in DEMOS:
        sizes = check_elf(scratch / 'build-a' / f'{name}.elf', layout, args.stack_reserve)
        check(stacks[name] <= args.stack_reserve,
              f'{name}: stack bound {stacks[name]} B exceeds the {args.stack_reserve} B reserve')
        print(f'FW_LAYOUT_PASS {name} text={sizes["text"]}/{layout["IMEM_BYTES"]} B '
              f'instructions={sizes["instructions"]} bss={sizes["bss"]}/{layout["DMEM_BYTES"]} B '
              f'stack<={stacks[name]}/{args.stack_reserve} B', flush=True)

    negative_cases(fw, scratch / 'negative')
    reuse_cases(fw, scratch / 'reuse')
    print('FW_CHECKS_PASS', flush=True)


if __name__ == '__main__':
    try:
        main()
    except CheckError as error:
        print(f'FW_CHECK_FAILED {error}', flush=True)
        raise SystemExit(1)
