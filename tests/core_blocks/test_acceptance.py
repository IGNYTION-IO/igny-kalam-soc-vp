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
check('BUDGET agrees', compare(ours('kalam-vp: BUDGET no EXIT' + COMPONENTS, code=3),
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
check('reference views', [acc.views_text(v) for v in acc.views_for('reference')],
      ['model', 'alu_adder=rtl', 'alu_adder=shadow', 'br_cmp=rtl', 'br_cmp=shadow',
       'alu_adder=rtl br_cmp=rtl', 'alu_adder=shadow br_cmp=shadow'])
check('planted views', [acc.views_text(v) for v in acc.views_for('planted')],
      ['alu_adder=rtl', 'alu_adder=shadow', 'br_cmp=rtl', 'br_cmp=shadow'])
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
      [f'reference lt kit:counters {v}' for v in
       ['model', 'alu_adder=rtl', 'alu_adder=shadow', 'br_cmp=rtl', 'br_cmp=shadow',
        'alu_adder=rtl br_cmp=rtl', 'alu_adder=shadow br_cmp=shadow']])
check('all labels', len(acc.selected_labels('', 'ut,lt')), 17 * 2 * 9)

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
                                             out.count('PASS     reference lt')), (0, 7, 7))
code, out = run_matrix(lambda preset: 'lt')
check('UT rows run at LT fail', (code, out.count('FAIL     reference ut'),
                                 out.count('PASS     reference lt')), (1, 7, 7))

for f in failures:
    print('FAILED', f)
print(f'test_acceptance: {"FAIL" if failures else "PASS"} ({len(failures)} failures)')
sys.exit(1 if failures else 0)
