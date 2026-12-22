#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_debug_checks.py
# Created     : 2026-11-30
# Description : Prove CPU debug gates against the admitted real platform graph.
# =============================================================================
"""Build the real graph, compare traces, and check isolated debug gate faults."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
TOOLS = Path.home() / 'Crucible'
CMAKE = TOOLS / 'tools/cmake/4.4.5/tool_bin/cmake'
MAKE = TOOLS / 'tools/make/4.4.1/tool_bin/make'
PYTHON = TOOLS / 'packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3'
TEST = ROOT / 'tests/cpu/debug/main.cpp'
TARGET = 'kalam_cpu_debug_test'
GATE = Path('kalam/cpu/detail/debug_gate.inl')
CASES = ('plain', 'common', 'neutral', 'interactive', 'bad_quantum', 'fetch_failure', 'halt_reset',
         'hold_plain', 'hold_gate', 'ranges', 'revisit', 'ready_edit', 'settle_failure')
FAULTS = (
    ('hold_does_not_rearm', 'hold_gate', 'if (chip_reset || core_hold) {',
     'if (chip_reset || (false && core_hold)) {', 'scheduled hold must restart and report both EBREAK visits'),
    ('highest_byte_first', 'ranges', 'for (unsigned lane = 0; lane < 4; ++lane)',
     'for (unsigned lane = 4; lane-- > 0; )', 'multi-byte access reports lowest watched byte'),
    ('write_points_hit_reads', 'ranges',
     '(p.kind == debug::point_kind::write && request.operation == memory_op::store)',
     '(p.kind == debug::point_kind::write)', 'multi-byte access reports lowest watched byte'),
    ('retain_preview_after_register_write', 'interactive',
     'core_.debug_replace(regs.x, regs.pc);\n    discard_preview(g);',
     'core_.debug_replace(regs.x, regs.pc);', 'register edit refreshes pure preview'),
    ('skip_execute_on_revisit', 'revisit', 'g.skip_execute_pc.reset();', '(void)g.skip_execute_pc;',
     'new visit to the same PC checks execute point again'),
    ('ignore_ready_interrupt', 'ready_edit',
     'else if (core_.state().initialized && halt_requested_.exchange(false, std::memory_order_relaxed))',
     'else if (false && core_.state().initialized && halt_requested_.exchange(false, std::memory_order_relaxed))',
     'interrupt must stop an already ready gate'),
    ('use_unsettled_registers', 'settle_failure',
     'debug::register_file{g.settled.x, g.settled.pc}',
     'debug::register_file{core_.state().x, core_.state().pc}',
     'failed edge snapshot exposes last settled registers and counts'),
    ('allow_reset_hold_register_edit', 'ready_edit', '!state.initialized || !ctrl.reset_n || ctrl.boot_hold',
     '(void(ctrl), !state.initialized)', 'expected debug refusal'),
    ('skip_quiescence', 'common', 'if (sc_core::sc_pending_activity_at_current_time())',
     'if (false && sc_core::sc_pending_activity_at_current_time())', 'expected debug refusal'),
    ('drop_watch', 'interactive',
     'if (!g.skip_watch && !g.pending->unreadable && !g.pending->planned.difference_)',
     'if (false && !g.skip_watch && !g.pending->unreadable && !g.pending->planned.difference_)',
     'execute point resume must reach the pending watch'),
    ('repeat_preview', 'interactive', 'if (g.pending && g.pending->epoch == g.token.epoch',
     'if (false && g.pending && g.pending->epoch == g.token.epoch', 'step consumes same preview'),
    ('ignore_stale', 'interactive', 'if (token != g.token)', 'if (false && token != g.token)',
     'expected debug refusal'),
    ('omit_fetch_accounting', 'common',
     'const auto word = transport(true, fetch_address(admitted.pc), 4, true, 0, admitted.cycle);',
     'const auto word = admitted.planned.instruction();', 'exact program execution counts'),
)


def hash_file(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def compile_mutant(build, out, overlay):
    out.mkdir(parents=True, exist_ok=True)
    entries = json.loads((build / 'compile_commands.json').read_text())
    [entry] = [item for item in entries if Path(item['file']).resolve() == TEST]
    command = entry.get('arguments') or shlex.split(entry['command'])
    obj = out / 'debug_gate.o'
    original_object = (Path(entry['directory']) / command[command.index('-o') + 1]).resolve()
    command[command.index('-o') + 1] = str(obj)
    command[1:1] = ['-I', str(overlay)]
    subprocess.run(command, cwd=entry['directory'], check=True)
    link = shlex.split((build / f'CMakeFiles/{TARGET}.dir/link.txt').read_text())
    [object_index] = [i for i, value in enumerate(link)
                      if (build / value).resolve() == original_object]
    link[object_index] = str(obj)
    link = [value for value in link if not value.startswith('-Wl,--dependency-file=')]
    binary = out / 'debug_gate'
    link[link.index('-o') + 1] = str(binary)
    subprocess.run(link, cwd=build, check=True)
    return binary


def run(binary, rung, case, logfile, failure=None):
    proc = subprocess.run([binary, rung, case], text=True, capture_output=True, timeout=20)
    log = proc.stdout + proc.stderr
    if logfile is not None:
        logfile.write_text(log)
    if failure is None:
        assert proc.returncode == 0 and 'DEBUG_GATE_PASS' in log, log
    else:
        assert proc.returncode == 1 and 'DEBUG_GATE_ASSERT' in log and failure in log, log
    return log


def functional_checks(binary, out=None):
    runs = []
    for rung in ('ut', 'lt'):
        traces = {}
        for case in CASES:
            log = run(binary, rung, case, None if out is None else out / f'{rung}-{case}.log')
            print('DEBUG_CASE_PASS', rung, case, flush=True)
            runs.append([rung, case])
            if case in ('plain', 'common', 'neutral', 'hold_plain', 'hold_gate'):
                traces[case] = log.split('TRACE_BEGIN\n', 1)[1].split('TRACE_END\n', 1)[0]
        assert traces['plain'] == traces['common'] == traces['neutral'], f'{rung}: architectural or IP trace differs'
        assert traces['hold_plain'] == traces['hold_gate'], f'{rung}: halt/reload trace differs'
        print('DEBUG_TRACE_MATCH', rung, flush=True)
    return runs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument('--build-dir', type=Path, help='build and run functional checks plus mutations')
    modes.add_argument('--binary', type=Path, help='run functional checks on the CMake-built executable')
    args = parser.parse_args()
    if args.binary is not None:
        functional_checks(args.binary.resolve())
        print('CPU_DEBUG_FUNCTIONAL_PASS', flush=True)
        return
    build = args.build_dir.resolve()
    if build == ROOT or ROOT in build.parents:
        parser.error('use a scratch build directory outside the source tree')
    out = build / 'cpu-debug-proof'
    receipt = out / 'result.json'
    receipt.unlink(missing_ok=True)
    tracked = [TEST, Path(__file__).resolve(), ROOT / 'cpu/iss.cpp', ROOT / 'CMakeLists.txt',
               *sorted((ROOT / 'cpu/include').rglob('*.hpp')), ROOT / 'cpu/include' / GATE]
    before = {str(path.relative_to(ROOT)): hash_file(path) for path in tracked}
    subprocess.run([CMAKE, '-S', ROOT, '-B', build, '-G', 'Unix Makefiles',
                    f'-DCMAKE_MAKE_PROGRAM={MAKE}', f'-DKALAM_PYTHON={PYTHON}',
                    '-DCMAKE_CXX_COMPILER=/usr/bin/g++'], check=True)
    subprocess.run([CMAKE, '--build', build, '--target', TARGET, '-j', '4'], check=True)
    binary = build / TARGET
    out.mkdir(parents=True, exist_ok=True)
    runs = functional_checks(binary, out)
    original = (ROOT / 'cpu/include' / GATE).read_text()
    for name, case, anchor, replacement, failure in FAULTS:
        assert original.count(anchor) == 1, name
        destination = out / name
        header = destination / 'overlay' / GATE
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text(original.replace(anchor, replacement))
        mutant = compile_mutant(build, destination, destination / 'overlay')
        run(mutant, 'lt', case, destination / 'run.log', failure)
        print('DEBUG_MUTATION_CAUGHT', name, flush=True)
    assert before == {str(path.relative_to(ROOT)): hash_file(path) for path in tracked}
    receipt.write_text(json.dumps(dict(result='CPU_DEBUG_CHECKS_PASS', cases=runs,
        mutations=[m[0] for m in FAULTS], source_sha256=before, binary_sha256=hash_file(binary)), indent=2) + '\n')
    print('CPU_DEBUG_CHECKS_PASS', flush=True)


if __name__ == '__main__':
    main()
