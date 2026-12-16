#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_acceptance.py
# Created     : 2026-12-03
# Description : Checks the acceptance harness's parsing and comparison without the kit.
# =============================================================================
"""Self-test of acceptance.py: each comparison rule passes agreeing runs and catches a run that
differs in exactly one thing. It needs no kit, tool or build.

Usage: python3 -I -B test_acceptance.py
"""
import importlib.util
import pathlib
import sys

spec = importlib.util.spec_from_file_location(
    'acceptance', pathlib.Path(__file__).resolve().parent / 'acceptance.py')
acc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(acc)

failures = []


def check(name, got, want):
    if got != want:
        failures.append(f'{name}: got {got!r}, want {want!r}')


KIT_PASS = ('00000002\n'
            'KALAM_VP RESULT status=PASS code=0x0 cycles=90 instret=90 firmware=counters.elf '
            '(EXIT written by firmware)\n')
KIT_FAIL = ('KALAM_VP RESULT status=FAIL code=0x19 cycles=161 instret=161 firmware=x.elf '
            '(EXIT written by firmware)\n')
KIT_SHADOW = ('SHADOW MISMATCH: core.br_cmp.taken_o rtl=0x0 model=0x1\n'
              'KALAM_VP RESULT status=SHADOW code=0x5ad cycles=154 instret=154 firmware=x.elf '
              '(core.br_cmp.taken_o rtl=0x0 model=0x1 at cycle 154, pc=0x00000270)\n')
KIT_TIMEOUT = ('KALAM_VP RESULT status=TIMEOUT code=0x0 cycles=99992 instret=99992 firmware=x.elf '
               '(no EXIT after 100000 cycles)\n')
COMPONENTS = ' preset=lt (loosely timed) cycles=95 instret=90 components: soc.cpu0=lt'


def raw(text):
    return text.encode() if isinstance(text, str) else text


# Both VPs are captured as bytes; the fixtures are written as text and encoded.
def pk(stdout):
    return acc.parse_kit(raw(stdout))


def po(stdout, stderr, code):
    return acc.parse_ours(raw(stdout), raw(stderr), code)


def ours(line, console='', code=0):
    return po(raw(console) + raw(line) + b'\n', b'', code)


def compare(got, kit, views, preset='lt'):
    return acc.compare(got, kit, views, preset)


# Parsing.
k = pk(KIT_PASS)
check('kit PASS', (k['status'], k['exit'], k['instret'], k['console']),
      ('PASS', 0, 90, b'00000002\n'))
k = pk(KIT_FAIL)
check('kit FAIL', (k['status'], k['exit'], k['instret']), ('FAIL', 0x19, 161))
k = pk(KIT_SHADOW)
check('kit SHADOW', (k['status'], k['console'], k['mismatch']),
      ('SHADOW', b'', ('br_cmp', 'taken_o', '0x0', '0x1', '154', '0x00000270')))
check('kit TIMEOUT', pk(KIT_TIMEOUT)['status'], 'BUDGET')
check('kit no result', pk('garbage\n')['status'], 'ERROR')
o = ours('kalam-vp: PASS exit=0' + COMPONENTS, '00000002\n')
check('ours PASS', (o['status'], o['exit'], o['instret'], o['console']),
      ('PASS', 0, 90, b'00000002\n'))
o = ours('kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x1 at cycle 159, pc=0x270' + COMPONENTS,
         code=5)
check('ours SHADOW', o['mismatch'], ('br_cmp', 'taken_o', '0x0', '0x1', '159', '0x270'))
check('ours no result', po('', 'boom', 4)['status'], 'ERROR')

# Agreeing runs pass.
shadow = {'br_cmp': 'shadow'}
check('PASS agrees', compare(ours('kalam-vp: PASS exit=0' + COMPONENTS, '00000002\n'),
                                 pk(KIT_PASS), {}), None)
check('SHADOW agrees (pc 0x270 = 0x00000270, cycles differ)',
      compare(ours('kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x1 at cycle 159, pc=0x270'
                       + COMPONENTS, code=5), pk(KIT_SHADOW), shadow), None)
check('BUDGET agrees',
      compare(ours('kalam-vp: BUDGET no EXIT within --max-cycles 100000' + COMPONENTS, code=3),
              pk(KIT_TIMEOUT), {}), None)

# Each single difference is caught.
kit = pk(KIT_PASS)
for name, run in [
        ('console', ours('kalam-vp: PASS exit=0' + COMPONENTS, '00000003\n')),
        ('instret', ours('kalam-vp: PASS exit=0' + COMPONENTS.replace('instret=90', 'instret=91'),
                          '00000002\n')),
        ('result', ours('kalam-vp: FAIL exit=0' + COMPONENTS, '00000002\n', code=1)),
        ('exit status', ours('kalam-vp: PASS exit=0' + COMPONENTS, '00000002\n', code=1)),
        ('error', po('', 'boom', 4))]:
    check(f'{name} differs', compare(run, kit, {}) is not None and
          not compare(run, kit, {}).startswith('BLOCKED:'), True)
kit = pk(KIT_FAIL)
fail_24 = ours('kalam-vp: FAIL exit=24' + COMPONENTS.replace('instret=90', 'instret=161'), code=1)
check('exit value differs', compare(fail_24, kit, {}) is not None, True)
kit = pk(KIT_SHADOW)
for name, line in [
        ('port', 'kalam-vp: SHADOW br_cmp.op_i rtl=0x0 model=0x1 at cycle 159, pc=0x270'),
        ('block', 'kalam-vp: SHADOW alu_adder.taken_o rtl=0x0 model=0x1 at cycle 159, pc=0x270'),
        ('rtl value', 'kalam-vp: SHADOW br_cmp.taken_o rtl=0x1 model=0x1 at cycle 159, pc=0x270'),
        ('model value', 'kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x0 at cycle 159, pc=0x270'),
        ('pc', 'kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x1 at cycle 159, pc=0x274'),
        ('detail', 'kalam-vp: SHADOW SHADOW_MISMATCH')]:
    run = ours(line + COMPONENTS, code=5)
    check(f'shadow {name} differs', compare(run, kit, shadow) is None, False)
check('mismatch in a block that is not shadowed',
      compare(ours('kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x1 at cycle 159, pc=0x270'
                       + COMPONENTS, code=5), kit, {'br_cmp': 'rtl'}) is None, False)

# The December 9 blocks stop shadow at their own outputs, as the kit names them.
for block, port in (('alu', 'res_o'), ('imm_gen', 'imm_o')):
    kit_line = (f'SHADOW MISMATCH: core.{block}.{port} rtl=0x10 model=0x0\n'
                'KALAM_VP RESULT status=SHADOW code=0x5ad cycles=20 instret=20 firmware=x.elf '
                f'(core.{block}.{port} rtl=0x10 model=0x0 at cycle 20, pc=0x0000002c)\n')
    ours_line = (f'kalam-vp: SHADOW {block}.{port} rtl=0x10 model=0x0 at cycle 25, pc=0x2c'
                 + COMPONENTS)
    check(f'{block} shadow agrees', compare(ours(ours_line, code=5), pk(kit_line),
                                            {block: 'shadow'}), None)
    check(f'{block} shadow needs the block shadowed', compare(
        ours(ours_line, code=5), pk(kit_line), {block: 'rtl'}) is None, False)
check('alu shadow at the adder port fails', compare(
    ours('kalam-vp: SHADOW alu.sum_o rtl=0x10 model=0x0 at cycle 25, pc=0x2c' + COMPONENTS,
         code=5),
    pk('KALAM_VP RESULT status=SHADOW code=0x5ad cycles=20 instret=20 firmware=x.elf '
       '(core.alu.sum_o rtl=0x10 model=0x0 at cycle 20, pc=0x0000002c)\n'), {'alu': 'shadow'})
      is None, False)

wrong_port = 'br_cmp.op_i rtl=0x0 model=0x1 at cycle 154, pc=0x00000270'
check('both VPs name an input port', compare(
    ours('kalam-vp: SHADOW ' + wrong_port + COMPONENTS, code=5),
    pk(KIT_SHADOW.replace('br_cmp.taken_o', 'br_cmp.op_i')), shadow) is None, False)

# The runner writes its refusals and its own errors on stderr (vp/kalam_vp.py), exit 2 and 4. A
# view the build does not have is BLOCKED: the runner's exact refusal, as measured with a build
# configured without the adder's RTL, for a block the row runs as rtl or shadow. Any other refusal
# fails, even one whose text holds the same parameter name.
VIEW_REFUSAL = ('kalam-vp: REFUSED the platform did not admit the configuration: CPU block view '
                'requires RTL: soc.cpu0.core.alu_adder.view\n'
                'kalam-vp: REFUSED (an rtl or shadow view needs the block in the build: '
                'configure it with -DKALAM_RTL_SRC_<block>=<your .sv files>; see '
                'docs/CORE_BLOCKS.md)\n')
o = po('', VIEW_REFUSAL, 2)
check('stderr refusal parsed', (o['status'], 'soc.cpu0.core.alu_adder.view' in o['text']),
      ('REFUSED', True))
for views in ({'alu_adder': 'rtl'}, {'alu_adder': 'shadow'}, {'alu_adder': 'rtl', 'br_cmp': 'rtl'}):
    why = compare(o, pk(KIT_PASS), views) or ''
    check(f'view refusal for {views} is BLOCKED', why.startswith('BLOCKED:'), True)
ELF_NAME = 'soc.cpu0.core.alu_adder.view.elf'
for name, run, views in [
        ('another block', o, {'br_cmp': 'rtl'}),
        ('a model view', o, {'alu_adder': 'model'}),
        ('no views', o, {}),
        ('exit status 4', po('', VIEW_REFUSAL, 4), {'alu_adder': 'rtl'}),
        ('a refusal on stdout', ours(VIEW_REFUSAL.splitlines()[0], code=2), {'alu_adder': 'rtl'}),
        ('an unrelated reason', po('', 'kalam-vp: REFUSED no such preset: xt\n', 2),
         {'alu_adder': 'rtl'}),
        ('an unreadable ELF named after the parameter', po(
            '', f'kalam-vp: REFUSED cannot read {ELF_NAME}: No such file or directory\n', 2),
         {'alu_adder': 'rtl'}),
        ('a bad ELF named after the parameter', po(
            '', f'kalam-vp: REFUSED {ELF_NAME}: the ELF entry point is not 0x0\n', 2),
         {'alu_adder': 'rtl'}),
        ('another platform refusal naming the parameter', po(
            '', 'kalam-vp: REFUSED the platform did not admit the configuration: invalid CPU block '
            'view soc.cpu0.core.alu_adder.view=rtl\n', 2), {'alu_adder': 'rtl'}),
        ('the view refusal with text after it', po(
            '', VIEW_REFUSAL.replace('alu_adder.view\n',
                                     'alu_adder.view (from ' + ELF_NAME + ')\n'), 2),
         {'alu_adder': 'rtl'}),
        ('a view refusal for another block', po(
            '', VIEW_REFUSAL.replace('alu_adder', 'br_cmp'), 2), {'alu_adder': 'rtl'}),
        ('malformed', po('', 'REFUSED soc.cpu0.core.alu_adder.view\n', 2),
         {'alu_adder': 'rtl'})]:
    why = compare(run, pk(KIT_PASS), views) or 'BLOCKED:'
    check(f'refusal for {name} fails', why.startswith('BLOCKED:'), False)
o = po('', 'kalam-vp: ERROR the simulator could not be built\n', 4)
check('stderr error parsed', o['status'], 'ERROR')

# The reported preset and CPU rung must be the row's (a UT row run at LT is not a UT pass).
lt_pass = ours('kalam-vp: PASS exit=0' + COMPONENTS, '00000002\n')
check('LT row, LT run', compare(lt_pass, pk(KIT_PASS), {}, 'lt'), None)
check('UT row, LT run fails', compare(lt_pass, pk(KIT_PASS), {}, 'ut') is None, False)
ut_pass = ours('kalam-vp: PASS exit=0' + COMPONENTS.replace('preset=lt (loosely timed)',
               'preset=ut (untimed)').replace('soc.cpu0=lt', 'soc.cpu0=ut'), '00000002\n')
check('UT row, UT run', compare(ut_pass, pk(KIT_PASS), {}, 'ut'), None)
mixed = ours('kalam-vp: PASS exit=0' + COMPONENTS.replace('soc.cpu0=lt', 'soc.cpu0=ut'),
             '00000002\n')
check('LT preset with a UT CPU fails', compare(mixed, pk(KIT_PASS), {}, 'lt') is None,
      False)
check('UT CPU under an LT preset, UT row, fails', compare(mixed, pk(KIT_PASS), {}, 'ut')
      is None, False)
# Only the CPU's own component counts: another component whose name ends in soc.cpu0 does not.
LEVELS = ' preset={} ({}) steps=95 instret=90 components: {}'
for name, line, row in [
        ('another component named like the CPU', LEVELS.format(
            'ut', 'untimed', 'other.soc.cpu0=ut soc.cpu0=lt'), 'ut'),
        ('the CPU only as a prefix', LEVELS.format('ut', 'untimed', 'soc.cpu0.core=ut'), 'ut'),
        ('a CPU named twice', LEVELS.format('ut', 'untimed', 'soc.cpu0=ut soc.cpu0=lt'), 'ut'),
        ('the preset only in the detail', ' preset=ut' + LEVELS.format(
            'lt', 'loosely timed', 'soc.cpu0=ut'), 'ut'),
        ('the levels only in the detail', ' components: soc.cpu0=ut' + LEVELS.format(
            'ut', 'untimed', 'soc.cpu0=lt'), 'ut'),
        ('no components', ' preset=ut (untimed) steps=95 instret=90', 'ut'),
        ('a word after the components', LEVELS.format('ut', 'untimed', 'soc.cpu0=ut and '
                                                     'soc.cpu0=lt'), 'ut'),
        ('text after the views', LEVELS.format('ut', 'untimed', 'soc.cpu0=ut') + ' views: '
         'alu_adder=rtl and more', 'ut')]:
    run = ours('kalam-vp: PASS exit=0' + line, '00000002\n')
    check(f'{name} fails', compare(run, pk(KIT_PASS), {}, row) is None, False)
check('the CPU among other components passes', compare(ours(
    'kalam-vp: PASS exit=0' + LEVELS.format('ut', 'untimed', 'other.soc.cpu0=lt soc.cnt0=ut '
                                            'soc.cpu0=ut soc.dmem=ut') + ' views: alu_adder=rtl',
    '00000002\n'), pk(KIT_PASS), {}, 'ut'), None)
no_rung = ours('kalam-vp: PASS exit=0 cycles=95 instret=90', '00000002\n')
check('no preset or CPU rung fails', compare(no_rung, pk(KIT_PASS), {}, 'lt') is None,
      False)

# A CPU halt: the runner's `HALT cause=<cause> pc=0x<8 hex> instret=N`, exit 6,
# compared with the kit's HALT by status, pc and instret.
KIT_HALT = ('KALAM_VP RESULT status=HALT code=0x0 cycles=3 instret=1 firmware=x.elf '
            '(board.soc_a: ECALL at pc=0x00000004 insn=0x00000073)\n')
HALT_LINE = ('kalam-vp: HALT cause={0} pc=0x{1:08x} instret={2} preset=lt (loosely timed) cycles=8 '
             'instret={2} components: soc.cpu0=lt')
k = pk(KIT_HALT)
check('kit HALT parsed', (k['status'], k.get('pc'), k['instret']), ('HALT', 4, 1))
HALT_TAIL = ' preset=lt (loosely timed) cycles=8 instret=1 components: soc.cpu0=lt'
o = ours(HALT_LINE.format('ecall', 4, 1), code=6)
check('ours HALT parsed', (o['status'], o.get('pc'), o['instret'], o.get('cause')),
      ('HALT', 4, 1, 'ecall'))
check('runner HALT exit status', acc.RUNNER_CODE.get('HALT'), 6)
check('halt agrees', compare(o, k, {}), None)
check('halt agrees whatever the cause is called',
      compare(ours(HALT_LINE.format('environment-call', 4, 1), code=6), k, {}), None)
for name, run in [
        ('pc', ours(HALT_LINE.format('ecall', 8, 1), code=6)),
        ('instret', ours(HALT_LINE.format('ecall', 4, 2), code=6)),
        ('exit status', ours(HALT_LINE.format('ecall', 4, 1), code=4)),
        ('no pc', ours('kalam-vp: HALT cause=ecall instret=1' + HALT_TAIL, code=6)),
        ('no instret', ours('kalam-vp: HALT cause=ecall pc=0x00000004' + HALT_TAIL, code=6)),
        ('a short pc', ours('kalam-vp: HALT cause=ecall pc=0x4 instret=1' + HALT_TAIL, code=6)),
        ('instret: the halt\'s field, not the counts',
         ours('kalam-vp: HALT cause=ecall pc=0x00000004 instret=2' + HALT_TAIL, code=6)),
        ('signal exit', po('', '', -11)),
        ('launch error', po('', 'Traceback (most recent call last):', 1))]:
    why = compare(run, k, {})
    check(f'halt {name} differs', why is not None and not why.startswith('BLOCKED:'), True)
check('a halt where the kit passes fails',
      (compare(ours(HALT_LINE.format('ecall', 4, 90), code=6), pk(KIT_PASS), {})
       or 'BLOCKED:').startswith('BLOCKED:'), False)
check('a pass where the kit halts fails',
      (compare(ours('kalam-vp: PASS exit=0' + COMPONENTS, code=0), k, {}) or 'BLOCKED:')
      .startswith('BLOCKED:'), False)
# compare() itself never accepts a missing halt field, even where the kit lacks it too.
bare = {'status': 'HALT', 'code': 6, 'text': HALT_LINE.format('ecall', 4, 1), 'instret': 1}
check('a halt without a pc fails, whatever the kit has', [
    compare({**bare, 'pc': None}, {**pk(KIT_HALT), 'pc': None}, {}) is None,
    compare({**bare, 'pc': None}, pk(KIT_HALT), {}) is None], [False, False])
check('the cause text cannot supply the instret', compare(ours(
    'kalam-vp: HALT cause=x/instret=1 pc=0x00000004 instret=2' + HALT_TAIL, code=6),
    pk(KIT_HALT), {}) is None, False)
no_pc = ours('kalam-vp: HALT cause=ecall instret=1' + HALT_TAIL, code=6)
check('neither side has a pc fails', compare(
    no_pc, pk(KIT_HALT.replace(' at pc=0x00000004', '')), {}) is None, False)
check('kit HALT without a pc fails', compare(
    o, pk(KIT_HALT.replace(' at pc=0x00000004', '')), {}) is None, False)
# Until the platform and runner report halts, the old failure stays BLOCKED, and only that one.
parked = po('', 'kalam-vp-sim: failed: the session parked during a plain run', 4)
check('the old parked failure is BLOCKED',
      (compare(parked, k, {}) or '').startswith('BLOCKED:'), True)
parked_3 = po('', 'kalam-vp-sim: failed: the session parked during a plain run', 3)
check('the parked message with another exit status fails',
      (compare(parked_3, k, {}) or 'BLOCKED:').startswith('BLOCKED:'), False)
other = po('', 'kalam-vp-sim: failed: something else', 4)
check('another error where the kit halts fails',
      (compare(other, k, {}) or 'BLOCKED:').startswith('BLOCKED:'), False)

# The runner prints the firmware's console, then its result as the last line of stdout. Console
# text that looks like a result line is console, on both VPs.
MARK = 'kalam-vp: diagnostic from firmware\n'
k = pk(MARK + KIT_HALT)
o = ours(HALT_LINE.format('ecall', 4, 1), MARK, code=6)
check('a console marker before a halt', (o['status'], o['console'], o.get('pc')),
      ('HALT', MARK.encode(), 4))
check('a console marker on an agreeing halt', compare(o, k, {}), None)
FAKE = HALT_LINE.format('ecall', 4, 1) + '\n'
o = ours(HALT_LINE.format('ecall', 8, 9), FAKE, code=6)
check('a result-shaped console line is console', (o.get('pc'), o['instret'], o['console']),
      (8, 9, FAKE.encode()))
check('a result-shaped console line ahead of a disagreeing halt fails',
      compare(o, pk(KIT_HALT), {}) is None, False)
o = ours('kalam-vp: FAIL exit=3' + COMPONENTS, 'kalam-vp: PASS exit=0' + COMPONENTS + '\n', code=1)
check('a PASS-shaped console line before a FAIL', o['status'], 'FAIL')
o = po('kalam-vp: PASS exit=0' + COMPONENTS + '\nmore output\n', '', 0)
check('a result line that is not the last line is not a result', o['status'], 'ERROR')
check('console bytes and a marker agree with the kit', compare(
    ours('kalam-vp: PASS exit=0' + COMPONENTS, MARK + '00000002\n'),
    pk(MARK + KIT_PASS), {}), None)
k = pk('KALAM_VP RESULT status=PASS code=0x0 cycles=1 instret=1 firmware=x (y)\n'
                  + KIT_HALT)
check('a kit result-shaped console line is console', (k['status'], k['pc'], k['console'][:15]),
      ('HALT', 4, b'KALAM_VP RESULT'))
check('kit output after its result line is not a result',
      pk(KIT_HALT + 'more\n')['status'], 'ERROR')
k = pk('SHADOW MISMATCH: printed by firmware\n' + KIT_PASS)
check('a kit console line starting SHADOW MISMATCH: is console', k['console'].startswith(
    b'SHADOW MISMATCH: printed by firmware\n'), True)

# Console output is compared as bytes: any byte value, and \r is not \n (SIM-01 prints the low
# byte of each PUTC write).
k = pk(b'\xff\n' + KIT_PASS.split('\n', 1)[1].encode())
o = ours('kalam-vp: PASS exit=0' + COMPONENTS, b'\xff\n')
check('a non-UTF-8 console byte parses', (k['console'], o['console']), (b'\xff\n', b'\xff\n'))
check('matching non-UTF-8 consoles agree', compare(o, k, {}), None)
check('a differing non-UTF-8 byte fails', compare(
    ours('kalam-vp: PASS exit=0' + COMPONENTS, b'\xfe\n'), k, {}) is None, False)
k = pk(b'X\r\n' + KIT_PASS.split('\n', 1)[1].encode())
check('the kit console keeps \\r', k['console'], b'X\r\n')
o = ours('kalam-vp: PASS exit=0' + COMPONENTS, b'X\n')
check('X\\r\\n against X\\n fails', compare(o, k, {}) is None, False)
check('X\\r\\n on both agrees', compare(ours('kalam-vp: PASS exit=0' + COMPONENTS, b'X\r\n'), k,
                                       {}), None)
check('a lone \\r does not end a line', pk(b'X\rKALAM_VP RESULT status=PASS code=0x0 cycles=1 '
                                         b'instret=1 firmware=x (y)\n')['status'], 'ERROR')
o = po(b'\xff' + ('kalam-vp: PASS exit=0' + COMPONENTS).encode() + b'\n', b'', 0)
check('a result line with a stray byte is not a result', o['status'], 'ERROR')
o = po(b'', b'kalam-vp: REFUSED cannot read \xff.elf: No such file or directory\n', 2)
check('a stderr line with a non-UTF-8 byte parses', o['status'], 'REFUSED')
check('report.json keeps the bytes readable', acc.report_json([{'console': b'X\r\n\xff'}]),
      '[\n {\n  "console": "X\\r\\n\\\\xff"\n }\n]')

# Every number is a whole field: digits (or hex digits) up to the format's own boundary. A field
# with any other byte inside it, or after its digits, is malformed and never agrees, on either VP.
# The pair below is a real UT run of a newline-printing program (both VPs: PASS, instret 14).
REAL_KIT = (b'X\r\nKALAM_VP RESULT status=PASS code=0x0 cycles=14 instret=14 firmware=newline.elf '
            b'(EXIT written by firmware)\n')
REAL_OURS = (b'X\r\nkalam-vp: PASS exit=0 preset=ut (untimed) steps=19 instret=14 components: '
             b'soc.cpu0=ut soc.dmem=ut\n')
check('the real pair agrees', compare(po(REAL_OURS, b'', 0), pk(REAL_KIT), {}, 'ut'), None)
check('a 0xff console byte with the real pair agrees', compare(
    po(REAL_OURS.replace(b'X\r', b'\xff\r'), b'', 0), pk(REAL_KIT.replace(b'X\r', b'\xff\r')),
    {}, 'ut'), None)
for name, kit_out, ours_out in [
        ('kit instret 14<0xff>7', REAL_KIT.replace(b'instret=14 ', b'instret=14\xff7 '), REAL_OURS),
        ('our instret 14<0xff>7', REAL_KIT, REAL_OURS.replace(b'instret=14 ', b'instret=14\xff7 ')),
        ('kit instret 14x', REAL_KIT.replace(b'instret=14 ', b'instret=14x '), REAL_OURS),
        ('our instret 14x', REAL_KIT, REAL_OURS.replace(b'instret=14 ', b'instret=14x ')),
        ('kit cycles 14<0xff>', REAL_KIT.replace(b'cycles=14 ', b'cycles=14\xff '), REAL_OURS),
        ('our steps 19<0xff>', REAL_KIT, REAL_OURS.replace(b'steps=19 ', b'steps=19\xff ')),
        ('kit code 0x0<0xff>', REAL_KIT.replace(b'code=0x0 ', b'code=0x0\xff '), REAL_OURS),
        ('our exit 0<0xff>', REAL_KIT, REAL_OURS.replace(b'exit=0 ', b'exit=0\xff ')),
        ('our exit 0x', REAL_KIT, REAL_OURS.replace(b'exit=0 ', b'exit=0x ')),
        ('kit instret at the end of the line', REAL_KIT.replace(
            b' firmware=newline.elf (EXIT written by firmware)', b''), REAL_OURS)]:
    k, o = pk(kit_out), po(ours_out, b'', 0)
    check(f'{name} does not agree', compare(o, k, {}, 'ut') is None, False)
check('the instret is the tail count, not an earlier field', compare(po(REAL_OURS.replace(
    b'exit=0 preset', b'exit=0 instret=14 preset').replace(b'steps=19 instret=14 ',
                                                           b'steps=19 instret=15 '), b'', 0),
    pk(REAL_KIT), {}, 'ut') is None, False)
check('a non-ASCII firmware path is opaque', compare(po(REAL_OURS, b'', 0), pk(REAL_KIT.replace(
    b'firmware=newline.elf', b'firmware=n\xffwline.elf')), {}, 'ut'), None)
SHADOW_OURS = ('kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x1 at cycle 159, pc=0x270' +
               COMPONENTS)
for name, kit_out, ours_line in [
        ('kit shadow pc 0x270<0xff>', KIT_SHADOW.encode().replace(b'pc=0x00000270)',
                                                                b'pc=0x00000270\xff1)'),
         SHADOW_OURS),
        ('our shadow pc 0x270<0xff>', KIT_SHADOW, SHADOW_OURS.encode().replace(
            b'pc=0x270 ', b'pc=0x270\xff1 ')),
        ('our shadow rtl 0x0<0xff>', KIT_SHADOW, SHADOW_OURS.encode().replace(
            b'rtl=0x0 ', b'rtl=0x0\xff ')),
        ('our shadow cycle 159<0xff>', KIT_SHADOW, SHADOW_OURS.encode().replace(
            b'cycle 159,', b'cycle 159\xff,'))]:
    check(f'{name} does not agree', compare(ours(ours_line, code=5), pk(kit_out),
                                            {'br_cmp': 'shadow'}) is None, False)
check('kit halt pc 0x4<0xff> does not agree', compare(
    ours(HALT_LINE.format('ecall', 4, 1), code=6),
    pk(KIT_HALT.encode().replace(b'pc=0x00000004 ', b'pc=0x00000004\xff1 ')), {}) is None, False)
check('our halt instret 1<0xff> does not agree', compare(
    ours(HALT_LINE.format('ecall', 4, 1).encode().replace(b'instret=1 preset', b'instret=1\xff '
                                                         b'preset'), code=6),
    pk(KIT_HALT), {}) is None, False)

# Every number is bounded to its native width before conversion (instret 64-bit, the EXIT value
# 32-bit in the kit and 64-bit in the runner, pc 32-bit): the largest value is accepted, one more
# is refused, and an all-digit field longer than any width (Python's int() refuses decimal text
# over 4,300 digits) is refused without a traceback. Refused fields never agree, even when both
# sides are equal.
def verdict(o_out, code, k_out, views=None):
    """compare() of two raw UT outputs; 'raised <error>' if parsing or comparing raised."""
    try:
        return compare(po(o_out, b'', code), pk(k_out), views or {}, 'ut')
    except Exception as error:   # noqa: BLE001 -- the point is that nothing raises
        return f'raised {type(error).__name__}'


MAX64, MAX32 = 2 ** 64 - 1, 2 ** 32 - 1
LONG = '9' * 4301
KIT_PASS_N = ('KALAM_VP RESULT status=PASS code=0x0 cycles=14 instret={} firmware=x.elf '
              '(EXIT written by firmware)\n')
TAIL_N = ' preset=ut (untimed) steps=19 instret={} components: soc.cpu0=ut\n'
OURS_PASS_N = 'kalam-vp: PASS exit=0' + TAIL_N
for name, n_kit, n_ours, agrees in [
        ('instret 2^64-1 on both', MAX64, MAX64, True),
        ('instret 2^64 on both', MAX64 + 1, MAX64 + 1, False),
        ('kit instret of 4,301 digits', LONG, 14, False),
        ('our instret of 4,301 digits', 14, LONG, False),
        ('instret of 4,301 digits on both', LONG, LONG, False)]:
    why = verdict(OURS_PASS_N.format(n_ours).encode(), 0, KIT_PASS_N.format(n_kit).encode())
    check(f'{name}: {"agrees" if agrees else "refused"}, no traceback',
          (why is None, str(why).startswith('raised')), (agrees, False))
check('a kit record with instret 2^64 is not a result', pk(KIT_PASS_N.format(MAX64 + 1))['status'],
      'ERROR')
check('a kit record with an EXIT value of 2^64 is not a result',
      pk(KIT_PASS_N.replace('code=0x0', f'code=0x{MAX64 + 1:x}').format(14))['status'], 'ERROR')
bare = {'status': 'PASS', 'code': 0, 'console': b'', 'text': OURS_PASS_N.format(14).rstrip()}
check('compare() refuses a missing count even where the kit has none', [
    compare({**bare, 'exit': 0, 'instret': None}, {**pk(KIT_PASS_N.format(14)), 'instret': None},
            {}, 'ut') is None,
    compare({**bare, 'exit': None, 'instret': 14}, {**pk(KIT_PASS_N.format(14)), 'exit': None},
            {}, 'ut') is None], [False, False])
KIT_FAIL_N = ('KALAM_VP RESULT status=FAIL code=0x{:x} cycles=14 instret=14 firmware=x.elf '
              '(EXIT written by firmware)\n')
OURS_FAIL_N = 'kalam-vp: FAIL exit={}' + TAIL_N.replace('{}', '14')
for name, e_kit, e_ours, agrees in [
        ('EXIT 2^64-1 on both, beyond the kit\'s 32-bit code', MAX64, MAX64, False),
        ('EXIT 2^64 on both', MAX64 + 1, MAX64 + 1, False),
        ('our EXIT of 4,301 digits', 3, LONG, False)]:
    why = verdict(OURS_FAIL_N.format(e_ours).encode(), 1, KIT_FAIL_N.format(e_kit).encode())
    check(f'{name}: {"agrees" if agrees else "refused"}, no traceback',
          (why is None, str(why).startswith('raised')), (agrees, False))
KIT_HALT_N = ('KALAM_VP RESULT status=HALT code=0x0 cycles=3 instret={} firmware=x.elf '
              '(board.soc_a: ECALL at pc=0x{} insn=0x00000073)\n')
OURS_HALT_N = ('kalam-vp: HALT cause=ecall pc=0x{} instret={} preset=ut (untimed) steps=8 '
               'instret=1 components: soc.cpu0=ut\n')
for name, kit_n, kit_pc, ours_n, ours_pc, agrees in [
        ('halt pc 2^32-1 and instret 2^64-1 on both', MAX64, 'ffffffff', MAX64, 'ffffffff', True),
        ('halt instret 2^64 on both', MAX64 + 1, '00000004', MAX64 + 1, '00000004', False),
        ('kit halt pc 2^32', 1, '100000000', 1, '00000004', False),
        ('our halt instret of 4,301 digits', 1, '00000004', LONG, '00000004', False)]:
    why = verdict(OURS_HALT_N.format(ours_pc, ours_n).encode(), 6,
                  KIT_HALT_N.format(kit_n, kit_pc).encode())
    check(f'{name}: {"agrees" if agrees else "refused"}, no traceback',
          (why is None, str(why).startswith('raised')), (agrees, False))
KIT_SHADOW_N = ('KALAM_VP RESULT status=SHADOW code=0x5ad cycles=154 instret=154 firmware=x.elf '
                '(core.br_cmp.taken_o rtl=0x{} model=0x1 at cycle 154, pc=0x{})\n')
OURS_SHADOW_N = ('kalam-vp: SHADOW br_cmp.taken_o rtl=0x{} model=0x1 at cycle 159, pc=0x{} '
                 'preset=ut (untimed) steps=160 instret=154 components: soc.cpu0=ut\n')
for name, rtl, pc, agrees in [
        ('shadow value and pc 2^32-1 on both', 'ffffffff', 'ffffffff', True),
        ('shadow value 2^32 on both', '100000000', '00000270', False),
        ('shadow pc 2^32 on both', '0', '100000000', False),
        ('shadow value of 4,301 hex digits on both', 'f' * 4301, '00000270', False)]:
    why = verdict(OURS_SHADOW_N.format(rtl, pc).encode(), 5, KIT_SHADOW_N.format(rtl, pc).encode(),
                  {'br_cmp': 'shadow'})
    check(f'{name}: {"agrees" if agrees else "refused"}, no traceback',
          (why is None, str(why).startswith('raised')), (agrees, False))

# Every other number either VP prints on its result line is checked too, at the width of the
# variable it prints, even where its value is shown but not compared (the counts of steps and
# cycles, a budget, an instruction word, a mismatch's cycle): the largest value still agrees, one
# more, or a 4,301-digit field, is refused, on each side and for each result.
MAX63 = 2 ** 63 - 1
KIT_ROW = {
    'PASS': 'KALAM_VP RESULT status=PASS code=0x0 cycles={cycles} instret=14 firmware=x.elf '
            '(EXIT written by firmware)\n',
    'FAIL': 'KALAM_VP RESULT status=FAIL code=0x3 cycles={cycles} instret=14 firmware=x.elf '
            '(EXIT written by firmware)\n',
    'BUDGET': 'KALAM_VP RESULT status=TIMEOUT code=0x0 cycles={cycles} instret=14 firmware=x.elf '
              '(no EXIT after {budget} cycles)\n',
    'HALT': 'KALAM_VP RESULT status=HALT code=0x0 cycles={cycles} instret=1 firmware=x.elf '
            '(board.soc_a: ECALL at pc=0x00000004 insn=0x{insn})\n',
    'SHADOW': 'KALAM_VP RESULT status=SHADOW code=0x5ad cycles={cycles} instret=154 firmware=x.elf '
              '(core.br_cmp.taken_o rtl=0x0 model=0x1 at cycle {cycle}, pc=0x00000270)\n'}
ROW_TAIL = ' preset=ut (untimed) steps={steps} instret={instret} components: soc.cpu0=ut\n'
OURS_ROW = {
    'PASS': ('kalam-vp: PASS exit=0' + ROW_TAIL, 0),
    'FAIL': ('kalam-vp: FAIL exit=3' + ROW_TAIL, 1),
    'BUDGET': ('kalam-vp: BUDGET no EXIT within --max-cycles {budget}' + ROW_TAIL, 3),
    'HALT': ('kalam-vp: HALT cause=ecall pc=0x00000004 instret=1' + ROW_TAIL, 6),
    'SHADOW': ('kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x1 at cycle {cycle}, pc=0x00000270'
               + ROW_TAIL, 5)}
ROW_FIELDS = {'cycles': '14', 'budget': '20000', 'insn': '00000073', 'cycle': '154', 'steps': '19'}
ROW_INSTRET = {'PASS': '14', 'FAIL': '14', 'BUDGET': '9', 'HALT': '1', 'SHADOW': '150'}
LIMITS = {64: (str(MAX64), str(MAX64 + 1), LONG), 63: (str(MAX63), str(MAX63 + 1), LONG),
          'x32': ('ffffffff', '100000000', 'f' * 4301)}
SHOWN = [   # (result, side, field, width): fields printed but not compared
    *[(r, 'kit', 'cycles', 64) for r in KIT_ROW], *[(r, 'ours', 'steps', 64) for r in KIT_ROW],
    ('BUDGET', 'kit', 'budget', 63), ('BUDGET', 'ours', 'budget', 63),
    ('HALT', 'kit', 'insn', 'x32'), ('SHADOW', 'kit', 'cycle', 64), ('SHADOW', 'ours', 'cycle', 64),
    *[(r, 'ours', 'instret', 64) for r in ('BUDGET', 'HALT', 'SHADOW')]]


def row_verdict(result, side=None, field=None, value=None):
    values = {**ROW_FIELDS, 'instret': ROW_INSTRET[result]}
    kit_text = KIT_ROW[result].format(**{**values, **({field: value} if side == 'kit' else {})})
    line, code = OURS_ROW[result]
    our_text = line.format(**{**values, **({field: value} if side == 'ours' else {})})
    return verdict(our_text.encode(), code, kit_text.encode(), {'br_cmp': 'shadow'})


for result in KIT_ROW:
    check(f'{result} row with every field in range agrees', row_verdict(result), None)
for result, side, field, width in SHOWN:
    top, over, long = LIMITS[width]
    got = [row_verdict(result, side, field, v) for v in (top, over, long)]
    check(f'{result}: {side} {field} at its largest agrees, one more and 4,301 digits are refused',
          [(why is None, str(why).startswith('raised')) for why in got],
          [(True, False), (False, False), (False, False)])
# The kit's EXIT value is the 32-bit RunResult.code; our EXIT value is the runner's 64-bit one.
KIT_CODE = KIT_ROW['FAIL'].replace('code=0x3', 'code=0x{code}').format(code='{code}', **ROW_FIELDS)
OURS_CODE = OURS_ROW['FAIL'][0].replace('exit=3', 'exit={exit}')
for name, code, exit_value, agrees in [
        ('kit EXIT 2^32-1, ours the same', 'ffffffff', MAX32, True),
        ('kit EXIT 2^32, ours the same', '100000000', MAX32 + 1, False),
        ('kit EXIT of 4,301 hex digits, ours 2^64-1', 'f' * 4301, MAX64, False)]:
    why = verdict(OURS_CODE.format(exit=exit_value, steps=19, instret=14).encode(), 1,
                  KIT_CODE.format(code=code).encode())
    check(f'{name}: {"agrees" if agrees else "refused"}, no traceback',
          (why is None, str(why).startswith('raised')), (agrees, False))
check('a kit record with an EXIT value of 2^32 is not a result',
      pk(KIT_CODE.format(code='100000000'))['status'], 'ERROR')
# The kit prints a mismatch's two values from 64-bit variables, ours from 32-bit ones: a kit value
# of 2^32 is a kit result that cannot agree; one of 2^64 is no result.
SHADOW_RTL = KIT_ROW['SHADOW'].replace('rtl=0x0', 'rtl=0x{rtl}').format(rtl='{rtl}', **ROW_FIELDS)
check('a kit mismatch value of 2^32 is a result', pk(SHADOW_RTL.format(rtl='100000000'))['status'],
      'SHADOW')
check('a kit mismatch value of 2^64 is not a result',
      pk(SHADOW_RTL.format(rtl=f'{MAX64 + 1:x}'))['status'], 'ERROR')
check('a kit mismatch value of 2^64-1 is a result',
      pk(SHADOW_RTL.format(rtl=f'{MAX64:x}'))['status'], 'SHADOW')
our_rtl = OURS_ROW['SHADOW'][0].replace('rtl=0x0', 'rtl=0x100000000').format(
    instret=150, **ROW_FIELDS)
check('our mismatch value of 2^32 never agrees, even with the same kit value',
      verdict(our_rtl.encode(), 5, SHADOW_RTL.format(rtl='100000000').encode(),
              {'br_cmp': 'shadow'}) is None, False)

# A record's numbers must be found where its result's format puts them: a budget, halt or mismatch
# detail that does not parse is no result (the kit) and never agrees (ours). The kit's detail is
# the last parenthesized text of its line, so a firmware path with parentheses does not move it.
PAREN = 'firmware=/w/blink(probe) (1).elf'
for result in KIT_ROW:
    kit_text = KIT_ROW[result].replace('firmware=x.elf', PAREN).format(
        **{**ROW_FIELDS, 'instret': ROW_INSTRET[result]})
    line, code = OURS_ROW[result]
    our_text = line.format(**{**ROW_FIELDS, 'instret': ROW_INSTRET[result]})
    check(f'{result} with parentheses in the firmware path agrees',
          verdict(our_text.encode(), code, kit_text.encode(), {'br_cmp': 'shadow'}), None)
    if result == 'BUDGET':
        for budget in (str(MAX63 + 1), '20\udcff7'):
            bad_kit = kit_text.replace('after 20000 cycles', f'after {budget} cycles')
            why = verdict(our_text.encode(), code,
                          bad_kit.encode('utf-8', 'surrogateescape'), {'br_cmp': 'shadow'})
            check(f'kit budget {budget!r} after a parenthesized path is refused',
                  (why is None, str(why).startswith('raised')), (False, False))
check('a kit TIMEOUT with \\xff inside its budget is not a result',
      pk(KIT_ROW['BUDGET'].format(**{**ROW_FIELDS, 'budget': '20\udcff7'})
         .encode('utf-8', 'surrogateescape'))['status'], 'ERROR')
check('a kit TIMEOUT whose detail has no budget is not a result',
      pk(KIT_ROW['BUDGET'].format(**ROW_FIELDS).replace('no EXIT after 20000 cycles', 'no EXIT'))
      ['status'], 'ERROR')
check('a kit HALT whose detail has no insn is not a result',
      pk(KIT_ROW['HALT'].format(**ROW_FIELDS).replace(' insn=0x00000073', ''))['status'], 'ERROR')
check('a kit SHADOW whose detail has no cycle is not a result',
      pk(KIT_ROW['SHADOW'].format(**ROW_FIELDS).replace(' at cycle 154,', ''))['status'], 'ERROR')
for budget in ('20\udcff7', '', '2O'):
    line, code = OURS_ROW['BUDGET']
    our_text = line.format(**{**ROW_FIELDS, 'instret': '9', 'budget': budget})
    why = verdict(our_text.encode('utf-8', 'surrogateescape'), code,
                  KIT_ROW['BUDGET'].format(**ROW_FIELDS).encode(), {'br_cmp': 'shadow'})
    check(f'our budget {budget!r} is refused', (why is None, str(why).startswith('raised')),
          (False, False))

# Both VPs' output reaches the parsers as the bytes the programs wrote: stand-ins for the kit's
# binary and for the runner write a console with \r\n and 0xff through kit_run() and our_run().
import os
import tempfile
CONSOLE = b'X\r\n\xff\n'
with tempfile.TemporaryDirectory() as tmp:
    t = pathlib.Path(tmp)
    (t / 'vp').mkdir()
    for path, result in ((t / 'kit-vp', KIT_PASS.split('\n', 1)[1]),
                         (t / 'vp' / 'kalam_vp.py', 'kalam-vp: PASS exit=0' + COMPONENTS + '\n')):
        path.write_text(f'#!{sys.executable} -I\nimport sys\n'
                        f'sys.stdout.buffer.write({CONSOLE + result.encode()!r})\n')
        os.chmod(path, 0o755)
    k = acc.kit_run(t, t / 'kit-vp', 'x.elf', {}, 100)
    o = acc.our_run(type('Args', (), {'python': sys.executable, 'root': t})(), t, 'x.elf', 'lt',
                    {}, 100)
    check('kit_run keeps the console bytes', (k['status'], k['console']), ('PASS', CONSOLE))
    check('our_run keeps the console bytes', (o['status'], o['console']), ('PASS', CONSOLE))
    check('the captured runs agree', compare(o, k, {}), None)

# The run matrix.
# The four blocks of the December 5 and 9 targets, each compared at its own output port.
check('blocks and ports', acc.PORT, {'alu_adder': 'sum_o', 'br_cmp': 'taken_o', 'alu': 'res_o',
                                     'imm_gen': 'imm_o'})
# Reference: model, each block rtl then shadow, the alu x alu_adder pairs that complete the nine
# combinations of the two views (with model, which the singles cover), all rtl, all shadow.
REFERENCE_VIEWS = [
    'model', 'alu_adder=rtl', 'alu_adder=shadow', 'br_cmp=rtl', 'br_cmp=shadow', 'alu=rtl',
    'alu=shadow', 'imm_gen=rtl', 'imm_gen=shadow', 'alu=rtl alu_adder=rtl',
    'alu=rtl alu_adder=shadow', 'alu=shadow alu_adder=rtl', 'alu=shadow alu_adder=shadow',
    'alu=rtl alu_adder=rtl br_cmp=rtl imm_gen=rtl',
    'alu=shadow alu_adder=shadow br_cmp=shadow imm_gen=shadow']
check('reference views', [acc.views_text(v) for v in acc.views_for('reference')], REFERENCE_VIEWS)
check('the nine alu x alu_adder combinations are all run', sorted({
    (v.get('alu', 'model'), v.get('alu_adder', 'model')) for v in acc.views_for('reference')
    if set(v) <= {'alu', 'alu_adder'}}), sorted(
    (a, b) for a in ('model', 'rtl', 'shadow') for b in ('model', 'rtl', 'shadow')))
check('week1 views', [acc.views_text(v) for v in acc.views_for('week1')],
      ['alu_adder=rtl', 'alu_adder=shadow', 'br_cmp=rtl', 'br_cmp=shadow',
       'alu_adder=rtl br_cmp=rtl', 'alu_adder=shadow br_cmp=shadow'])
check('planted views', [acc.views_text(v) for v in acc.views_for('planted')],
      ['alu_adder=rtl', 'alu_adder=shadow', 'br_cmp=rtl', 'br_cmp=shadow', 'alu=rtl',
       'alu=shadow', 'imm_gen=rtl', 'imm_gen=shadow'])
# Both VPs build the same RTL for each variant: every block's RTL in the kit, with the variant's
# sources; the planted ALU is the reference ALU with one sub-block replaced.
check('kit RTL blocks', acc.kit_make_args('reference'), ['RTL=alu_adder br_cmp alu imm_gen'])
check('our RTL sources, reference', acc.cmake_rtl_args('reference'), [])
k_args, o_args = acc.kit_make_args('planted'), acc.cmake_rtl_args('planted')
check('kit planted alu', [a for a in k_args if a.startswith('SRC_alu=')], [
    'SRC_alu=../rtl_ref/core/alu.sv ../rtl_ref/core/alu_adder.sv ../rtl_ref/core/alu_shifter.sv '
    f'{acc.HERE / "planted/alu_logic.sv"} ../rtl_ref/core/alu_slt.sv'])
check('kit planted imm_gen', [a for a in k_args if a.startswith('SRC_imm_gen=')],
      [f'SRC_imm_gen={acc.HERE / "planted/imm_gen.sv"}'])
check('our planted alu', [a for a in o_args if a.startswith('-DKALAM_RTL_SRC_alu=')], [
    '-DKALAM_RTL_SRC_alu=rtl/core/alu.sv;rtl/core/alu_adder.sv;rtl/core/alu_shifter.sv;'
    'tests/core_blocks/planted/alu_logic.sv;rtl/core/alu_slt.sv'])
check('our planted imm_gen', [a for a in o_args if a.startswith('-DKALAM_RTL_SRC_imm_gen=')],
      ['-DKALAM_RTL_SRC_imm_gen=tests/core_blocks/planted/imm_gen.sv'])
# The builds use those arguments: record the commands with a stand-in run().
def recorded_builds(variant):
    seen, saved = [], (acc.run, acc.need_tool)
    acc.run = lambda cmd, cwd=None, log=None, env=None: (seen.append([str(c) for c in cmd]),
                                                          (0, ''))[1]
    acc.need_tool = lambda name: name
    try:
        with tempfile.TemporaryDirectory() as tmp:
            t = pathlib.Path(tmp)
            (t / 'kit').mkdir()
            a = type('Args', (), {'cmake': 'cmake', 'make': 'make', 'root': t, 'cxx': 'g++',
                                  'python': 'python', 'kit': t / 'kit', 'systemc': t})()
            acc.build_ours(a, t, variant)
            try:
                acc.build_kit(a, t, variant)
            except acc.Blocked:
                pass   # no kit binary is built here; the command is what is checked
    finally:
        acc.run, acc.need_tool = saved
    return seen


seen = recorded_builds('planted')
check('our configure gets the planted sources', [c for c in seen[0] if c.startswith(
    '-DKALAM_RTL_SRC_')], acc.cmake_rtl_args('planted'))
check('the kit make gets every block and the planted sources',
      [c for c in seen[-1] if c.startswith(('RTL=', 'SRC_'))], acc.kit_make_args('planted'))
check('every planted and student source exists', [f for v in acc.VARIANTS.values()
      for files in (v['ours'] or {}).values() for f in files
      if f.startswith('tests/') and not (acc.HERE.parent.parent / f).is_file()], [])
check('no program both run and listed as not run',
      set(acc.KIT_PROGRAMS) & set(acc.KIT_NOT_RUN), set())

# --only that matches no case compares nothing: exit 2 with a diagnostic, before any input is
# needed. A matching --only gets past the selection (and here stops at the missing kit).
import subprocess
SCRIPT = pathlib.Path(__file__).resolve().parent / 'acceptance.py'
NOWHERE = pathlib.Path(__file__).resolve().parent / 'no-such-directory'


def run_main(only):
    return subprocess.run([sys.executable, '-I', '-B', str(SCRIPT), '--root', str(NOWHERE),
                           '--kit', str(NOWHERE), '--scratch', str(NOWHERE), '--cmake', 'cmake',
                           '--make', 'make', '--systemc', str(NOWHERE), '--only', only],
                          capture_output=True, text=True)


r = run_main('no-case-has-this-label')
check('unmatched --only exits 2', r.returncode, 2)
check('unmatched --only says so', '--only' in r.stdout and 'matches no case' in r.stdout, True)
r = run_main('reference lt kit:counters ')
check('matched --only passes the selection', (r.returncode, 'matches no case' in r.stdout),
      (2, False))
check('selected labels', acc.selected_labels('reference lt kit:counters ', 'ut,lt'),
      [f'reference lt kit:counters {v}' for v in REFERENCE_VIEWS])
check('all labels', len(acc.selected_labels('', 'ut,lt')), (15 + 6 + 8) * 2 * 9)

# The main loop compares each row at its own level: stand-in builds and runs, with a runner that
# reports the level it was asked for, pass; one that runs every row at LT fails the UT rows.
import contextlib
import io
import tempfile


def run_matrix(level_of):
    with tempfile.TemporaryDirectory() as tmp:
        t = pathlib.Path(tmp)
        for f in ('kit/sc/Makefile', 'kit/fw/Makefile', 'kit/rtl_ref/core/week1/alu_adder.sv',
                  'sdk/include/systemc.h', 'root/vp/kalam_vp.py'):
            (t / f).parent.mkdir(parents=True, exist_ok=True)
            (t / f).write_text('')
        (t / 'scratch').mkdir()
        saved = {n: getattr(acc, n) for n in ('build_firmware', 'build_kit', 'build_ours',
                                              'kit_run', 'our_run')}
        acc.build_firmware = lambda args, scratch: [('kit', 'counters', t / 'counters.elf')]
        acc.build_kit = lambda args, scratch, variant: (None, None)
        acc.build_ours = lambda args, scratch, variant: None
        acc.kit_run = lambda kit, binary, elf, views, cycles: pk(KIT_PASS)
        acc.our_run = lambda args, build, elf, preset, views, cycles: ours(
            'kalam-vp: PASS exit=0' + COMPONENTS.replace('preset=lt', f'preset={level_of(preset)}')
            .replace('soc.cpu0=lt', f'soc.cpu0={level_of(preset)}'), '00000002\n')
        argv, sys.argv = sys.argv, ['acceptance.py', '--root', str(t / 'root'), '--kit',
                                    str(t / 'kit'), '--scratch', str(t / 'scratch'), '--cmake', 'x',
                                    '--make', 'x', '--systemc', str(t / 'sdk'),
                                    '--only', 'reference ']
        out = io.StringIO()
        try:
            with contextlib.redirect_stdout(out):
                code = acc.main()
        finally:
            sys.argv = argv
            for n, f in saved.items():
                setattr(acc, n, f)
        return code, out.getvalue()


code, out = run_matrix(lambda preset: preset)
check('every row at its own level passes', (code, out.count('PASS     reference ut'),
                                             out.count('PASS     reference lt')), (0, 15, 15))
code, out = run_matrix(lambda preset: 'lt')
check('UT rows run at LT fail', (code, out.count('FAIL     reference ut'),
                                 out.count('PASS     reference lt')), (1, 15, 15))

for f in failures:
    print('FAILED', f)
print(f'test_acceptance: {"FAIL" if failures else "PASS"} ({len(failures)} failures)')
sys.exit(1 if failures else 0)
