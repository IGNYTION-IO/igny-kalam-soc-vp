#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_header_audit_checks.py
# Created     : 2026-11-27
# Description : Prove header audits stay correct under parallel builds.
# =============================================================================
"""Force overlapping native audits, then repeat clean parallel root builds."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

import run_checks as common

ROOT = common.ROOT
SOURCES = tuple('tests/platform/' + part + 'main.cpp' for part in ('', 'ip/', 'memory/', 'simctl/', 'decoder/')) + (
    'tests/cpu/debug/main.cpp',
)


def configure(build):
    common.run([common.CMAKE, '-S', ROOT, '-B', build, '-G', 'Unix Makefiles',
                f'-DCMAKE_MAKE_PROGRAM={common.MAKE}', '-DCMAKE_CXX_COMPILER=/usr/bin/g++', f'-DKALAM_PYTHON={common.PYTHON}'])


def source_pins():
    return {str(p.relative_to(ROOT)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(ROOT.rglob('*')) if p.is_file() and
            not any(part in ('.git', '__pycache__', 'exchanges') for part in p.relative_to(ROOT).parts)}


def session_available():
    return all((ROOT / 'debug' / child / 'CMakeLists.txt').is_file() for child in ('rsp', 'kalam'))


def runner_available():
    """The runner's simulator is built only on the session, like the session's own test."""
    return session_available() and (ROOT / 'vp' / 'CMakeLists.txt').is_file()


def expected_sources():
    session = 'tests/platform/debug_session/main.cpp'
    runner = 'vp/main.cpp'
    return SOURCES + ((session,) if session_available() else ()) + ((runner,) if runner_available() else ())


def overlap_check(build):
    """Pause at the real auditor's entry, after all expected projections were written."""
    entries = json.loads((build / 'compile_commands.json').read_text())
    chosen = [[e for e in entries if Path(e['file']).resolve() == ROOT / source] for source in expected_sources()]
    assert all(len(group) == 1 for group in chosen), 'expected exactly one command per native consumer'
    with tempfile.TemporaryDirectory(prefix='kalam-audit-overlap-') as tmp:
        scratch = Path(tmp)
        adapter = scratch / 'cmake/audit_consumer.py'
        adapter.parent.mkdir(); shutil.copyfile(ROOT / 'cmake/audit_consumer.py', adapter)
        auditor = scratch / 'adapters/readiness/g1/audit_headers.py'
        auditor.parent.mkdir(parents=True)
        # Test-only scheduling instrumentation. The real compiler/dependency audit
        # below is unchanged; no successful audit or compiler output is fabricated.
        auditor.write_text((ROOT / 'adapters/readiness/g1/audit_headers.py').read_text() + '''
import os as _test_os, time as _test_time
_real_audit = audit
def audit(build, sdk):
    barrier = Path(_test_os.environ['KALAM_AUDIT_BARRIER'])
    (barrier / _test_os.environ['KALAM_AUDIT_INDEX']).touch()
    deadline = _test_time.monotonic() + 20
    while len(list(barrier.iterdir())) != int(_test_os.environ['KALAM_AUDIT_COUNT']):
        if _test_time.monotonic() >= deadline: raise RuntimeError('overlap barrier timed out')
        _test_time.sleep(.01)
    actual = json.loads((build / 'compile_commands.json').read_text())
    expected = json.loads(_test_os.environ['KALAM_AUDIT_EXPECTED'])
    if actual != expected: raise AssertionError('CONSUMER_COMMAND_CLOBBERED')
    return _real_audit(build, sdk)
''')
        barrier = scratch / 'barrier'; barrier.mkdir()
        processes = []
        for index, group in enumerate(chosen):
            env = dict(os.environ, KALAM_AUDIT_BARRIER=str(barrier), KALAM_AUDIT_INDEX=str(index),
                       KALAM_AUDIT_EXPECTED=json.dumps(group), KALAM_AUDIT_COUNT=str(len(chosen)))
            command = [common.PYTHON, '-B', adapter, '--build-dir', build, '--sdk', common.SDK,
                       '--source', group[0]['file']]
            processes.append(subprocess.Popen([str(a) for a in command], text=True, stdout=subprocess.PIPE,
                                              stderr=subprocess.PIPE, env=env))
        results = []
        try:
            for process in processes:
                out, err = process.communicate(timeout=40)
                results.append((process.returncode, out + err))
        finally:
            for process in processes:
                if process.poll() is None: process.kill(); process.wait()
        assert all(code == 0 and 'G1_HEADERS_PINNED' in output for code, output in results), (
            'PARALLEL_AUDIT_ISOLATION_FAILED', results)
    print('PARALLEL_AUDIT_OVERLAP_PASS', flush=True)


def projection_checks(build):
    entries = json.loads((build / 'compile_commands.json').read_text())
    expected = {str(ROOT / source): next(e for e in entries if Path(e['file']).resolve() == ROOT / source)
                for source in expected_sources()}
    reports = list((build / 'consumer-header-audits').rglob('header-audit.json'))
    assert len(reports) == len(expected), 'NATIVE_AUDIT_REPORT_SET_REFUSED'
    found = {}
    for path in reports:
        projection = json.loads((path.parent / 'compile_commands.json').read_text())
        assert len(projection) == 1
        file = str(Path(projection[0]['file']).resolve())
        assert file in expected and file not in found and projection[0] == expected[file], 'NATIVE_AUDIT_COMMAND_REFUSED'
        report = json.loads(path.read_text())
        assert report['result'] == 'G1_HEADERS_PINNED' and not report['foreign_headers'] and not report['missing_headers']
        assert file in report['compiler_command'] and report['header_sha256'], 'NATIVE_AUDIT_SOURCE_REFUSED'
        found[file] = dict(report=str(path.relative_to(build)), sha256=hashlib.sha256(path.read_bytes()).hexdigest())
    assert set(found) == set(expected)
    return found


def refusal_checks(scratch):
    second = common.second_systemc(scratch)
    for name, code, flags, field in (
        ('missing_critical', '#include <systemc>\n', ['-I', str(common.SDK / 'include')], 'missing_headers'),
        ('foreign_headers', '#include <systemc>\n#include <cci_configuration>\n',
         ['-isystem', str(second), '-idirafter', str(common.SDK / 'include')], 'foreign_headers'),
    ):
        build = scratch / name; build.mkdir()
        source = build / 'main.cpp'; source.write_text(code)
        entry = dict(directory=str(build), file=str(source),
                     arguments=['/usr/bin/g++', '-std=c++17', *flags, '-c', str(source)])
        (build / 'compile_commands.json').write_text(json.dumps([entry]))
        result = subprocess.run([str(a) for a in [common.PYTHON, '-B', ROOT / 'cmake/audit_consumer.py',
                                '--build-dir', build, '--sdk', common.SDK, '--source', source]], text=True, capture_output=True)
        assert result.returncode != 0 and 'G1_HEADER_REFUSED' in result.stdout + result.stderr, (name, result)
        reports = list(build.rglob('header-audit.json')); assert len(reports) == 1
        report = json.loads(reports[0].read_text()); assert report['result'] == 'G1_HEADERS_REFUSED' and report[field]
        assert name == 'missing_critical' or str((second / 'systemc').resolve()) in report[field], report
        print('NATIVE_AUDIT_REFUSAL_PASS', name, flush=True)


def test_inventory(build):
    inventory = json.loads(common.run([common.CTEST, '--test-dir', build, '--show-only=json-v1'], quiet=True))['tests']
    names = {test['name'] for test in inventory}
    assert len(names) == len(inventory), 'duplicate tests in root CTest inventory'
    assert 'cpu_debug' in names, 'required CPU debug test is missing'
    if session_available():
        required = {'platform_debug_session_' + case for case in
                    ('ut', 'lt', 'budget', 'failure', 'quantum', 'sink_failure', 'kernel_failure')}
        block_modes = ('model', 'rtl', 'shadow', 'rtl_adder', 'rtl_comparator',
                       'shadow_adder', 'shadow_comparator', 'missing')
        required.update(f'platform_debug_session_blocks_{rung}_{mode}'
                        for rung in ('ut', 'lt') for mode in block_modes)
        halt_cases = ('ecall', 'ebreak', 'illegal', 'misaligned_load', 'misaligned_store',
                      'misaligned_target', 'attach', 'endpoint', 'target', 'budget_edge')
        required.update(f'platform_debug_session_halt_{rung}_{case}'
                        for rung in ('ut', 'lt') for case in halt_cases)
        views = ('model', 'rtl', 'shadow')
        matrix = [f'{alu}_{adder}' for alu in views for adder in views]
        faults = [f'{mode}_{block}_{probe}' for mode in ('rtl', 'shadow')
                  for block, probes in (('alu', ('add', 'sub', 'shift', 'logic', 'slt')),
                                        ('imm', ('i', 's', 'b', 'u', 'j'))) for probe in probes]
        datapath_cases = matrix + faults + ['alu', 'imm_gen'] + [f'{mode}_imm_correct' for mode in views]
        required.update(f'platform_debug_session_datapath_{rung}_{case}'
                        for rung in ('ut', 'lt') for case in datapath_cases)
        missing = required - names
        assert not missing, f'required platform debug session tests are missing: {sorted(missing)}'
    return names


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--repeat', type=int, default=4)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    assert not build.is_relative_to(ROOT), 'keep proof outputs outside the source tree'
    receipt = build / 'header-audit-result.json'
    receipt.unlink(missing_ok=True)
    if args.repeat < 4:
        parser.error('at least four clean parallel builds required')
    build.mkdir(parents=True, exist_ok=True)
    before, libraries = source_pins(), common.library_pins()
    overlap = build / 'overlap'; configure(overlap); overlap_check(overlap)
    with tempfile.TemporaryDirectory(prefix='kalam-audit-refusals-') as tmp:
        refusal_checks(Path(tmp))
    runs = []
    for index in range(args.repeat):
        output = build / f'parallel-{index}'
        assert not output.exists(), 'parallel proof requires fresh build directories'
        configure(output)
        common.run([common.CMAKE, '--build', output, '-j', '8'])
        audits = projection_checks(output)
        runs.append(dict(build=str(output), audits=audits))
        print('CLEAN_PARALLEL_BUILD_PASS', index, flush=True)
    last = Path(runs[-1]['build'])
    expected = test_inventory(last)
    junit = last / 'all-tests.xml'; junit.unlink(missing_ok=True)
    common.run([common.CTEST, '--test-dir', last, '--output-on-failure', '--no-tests=error', '--output-junit', junit])
    cases = ET.parse(junit).getroot().findall('testcase')
    assert len(cases) == len(expected) and {c.get('name') for c in cases} == expected
    assert all(c.get('status') == 'run' and all(c.find(tag) is None for tag in ('failure', 'error', 'skipped')) for c in cases)
    assert source_pins() == before, 'source changed during parallel proof'
    assert common.library_pins() == libraries, 'SDK changed during parallel proof'
    report = dict(result='HEADER_AUDIT_CHECKS_PASS', jobs=8, runs=runs, source_sha256=before,
                  sdk_library_sha256=libraries, executed_tests=sorted(expected),
                  junit_sha256=hashlib.sha256(junit.read_bytes()).hexdigest())
    receipt.write_text(json.dumps(report, indent=2) + '\n')
    print('HEADER_AUDIT_CHECKS_PASS', flush=True)


if __name__ == '__main__': main()
