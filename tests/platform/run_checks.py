#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_checks.py
# Created     : 2026-11-14
# Description : Build and prove the UT/LT platform skeleton and SDK refusals.
# =============================================================================
"""Build and prove the UT/LT consumer skeleton, including SDK refusal paths."""
import argparse
import hashlib
import importlib.util
import json
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
HOME = Path.home()
SDK = HOME / 'Crucible/tools/systemc/3.0.2/systemc'
CMAKE = HOME / 'Crucible/tools/cmake/4.4.5/tool_bin/cmake'
CTEST = HOME / 'Crucible/tools/cmake/4.4.5/cmake/bin/ctest'
MAKE = HOME / 'Crucible/tools/make/4.4.1/tool_bin/make'
PYTHON = HOME / 'Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3'
CANDIDATE = (
    'CMakeLists.txt', 'adapters/include/kalam/adapters/sdk.hpp', 'cmake/audit_consumer.py',
    'cpu/README.md', 'cpu/include/kalam/cpu/views.hpp', 'platform/README.md',
    'platform/include/kalam/platform/skeleton.hpp', 'tests/platform/main.cpp',
    'tests/platform/mutations.py', 'tests/platform/run_checks.py', 'tests/platform/test_build_hooks.py',
    'tests/platform/test_ctest_inventory.py',
)
EXPECTED_TESTS = frozenset('wrapper_' + name for name in (
    'ut', 'lt1', 'lt16', 'misaligned', 'misaligned_lh', 'misaligned_lhu', 'fetch_error',
    'typed_error', 'undefined', 'response_error', 'missing_response', 'latency', 'wait',
    'reset', 'hold', 'input1', 'input16', 'hole', 'pause', 'unwind', 'clock',
    'zero_quantum', 'rung', 'typo', 'budget', 'raw_defaults_ut', 'raw_defaults_lt', 'delayed_controls',
)) | {'platform_build_hooks', 'platform_ctest_inventory'}


def source_pins():
    files = [ROOT / name for name in CANDIDATE]
    files += [ROOT / name for name in ('cpu/iss.cpp', 'cpu/include/kalam/cpu/iss.hpp',
                                     'cmake/KalamSystemC.cmake', 'adapters/readiness/g1/audit_headers.py')]
    files += list((ROOT / 'ip/common/include').rglob('*.hpp'))
    files += list((ROOT / 'spec/include').rglob('*.hpp'))
    files += list((ROOT / 'cmake').rglob('*.cmake'))
    for directory in ('ip', 'devices', 'models', 'rtl', 'adapters/verilator', 'adapters/ksb_pins',
                      'vp', 'fw', 'tests/ip', 'tests/devices', 'tests/rtl', 'tests/vp', 'tests/fw'):
        files += list((ROOT / directory).rglob('CMakeLists.txt'))
    return {str(p.relative_to(ROOT)): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(set(files))}


def library_pins():
    return {name: hashlib.sha256((SDK / 'lib' / name).read_bytes()).hexdigest()
            for name in ('libsystemc.so.3.0.2', 'libcci.so.1.0.2')}


def run(args, *, expected=0, marker=None, env=None, quiet=False):
    p = subprocess.run([str(a) for a in args], cwd=ROOT, env=env, text=True, capture_output=True)
    output = p.stdout + p.stderr
    if p.returncode != expected or (marker and marker not in output):
        raise AssertionError(f'command {args!r}: exit {p.returncode}, expected {expected}, marker {marker!r}\n{output}')
    if not quiet:
        print(output.rstrip(), flush=True)
    return output


def ctest_checks(build, *, labels='wrapper|build-hooks', expected_commands=None):
    junit = build / 'wrapper-ctest.xml'
    junit.unlink(missing_ok=True)
    selection = [CTEST, '--test-dir', build, '-L', labels]
    inventory = json.loads(run([*selection, '--show-only=json-v1'], quiet=True))
    selected = [test['name'] for test in inventory['tests']]
    require_test_set(selected, 'CTEST_INVENTORY_REFUSED')
    expected = expected_commands if expected_commands is not None else {
        name: ([str(build / 'kalam_wrapper_test'), name.removeprefix('wrapper_')]
               if name.startswith('wrapper_') else
               [str(PYTHON), '-B', str(ROOT / 'tests/platform' /
                ('test_build_hooks.py' if name == 'platform_build_hooks' else 'test_ctest_inventory.py'))])
        for name in EXPECTED_TESTS}
    for test in inventory['tests']:
        assert test.get('command') == expected[test['name']], f'CTEST_COMMAND_REFUSED: {test}'
    run([*selection, '--output-on-failure', '--no-tests=error', '--output-junit', junit])
    cases = ET.parse(junit).getroot().findall('testcase')
    executed = [case.attrib['name'] for case in cases]
    require_test_set(executed, 'CTEST_EXECUTION_REFUSED')
    unsuccessful = [case.attrib['name'] for case in cases
                    if case.get('status') != 'run' or any(case.find(tag) is not None
                                                         for tag in ('failure', 'error', 'skipped'))]
    assert not unsuccessful, f'CTEST_EXECUTION_REFUSED: required cases did not pass: {unsuccessful}'
    return dict(labels=labels, commands=expected, expected_tests=sorted(EXPECTED_TESTS), executed_tests=sorted(executed),
                junit_sha256=hashlib.sha256(junit.read_bytes()).hexdigest())


def require_test_set(names, marker):
    missing = sorted(EXPECTED_TESTS - set(names))
    unexpected = sorted(set(names) - EXPECTED_TESTS)
    assert not missing and not unexpected and len(names) == len(EXPECTED_TESTS), (
        f'{marker}: missing={missing}, unexpected={unexpected}, '
        f'count={len(names)}, expected={len(EXPECTED_TESTS)}')


def second_systemc(scratch):
    """Copy the SDK's SystemC headers outside it: a stand-in for a second, same-version install.

    The guards compare canonical paths, so they must refuse this copy as they would a
    distribution's SystemC package. Making it here keeps the negative independent of the host.
    """
    include = scratch / 'second-systemc/include'
    include.mkdir(parents=True)
    for name in ('systemc', 'systemc.h', 'sysc', 'tlm', 'tlm.h', 'tlm_core', 'tlm_utils'):
        source = SDK / 'include' / name
        (shutil.copytree if source.is_dir() else shutil.copy2)(source, include / name)
    return include


def header_negatives(scratch):
    spec = importlib.util.spec_from_file_location('g1_audit', ROOT / 'adapters/readiness/g1/audit_headers.py')
    audit = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(audit)
    second = second_systemc(scratch)
    for name, source, flags in [
        ('missing_critical', '#include <systemc>\n', ['-I', str(SDK / 'include')]),
        ('foreign_headers', '#include <systemc>\n#include <cci_configuration>\n',
         ['-isystem', str(second), '-idirafter', str(SDK / 'include')]),
    ]:
        build = scratch / name
        build.mkdir()
        main = build / 'main.cpp'
        main.write_text(source)
        command = dict(directory=str(build), file=str(main), arguments=['/usr/bin/g++', '-std=c++17', *flags, '-c', str(main)])
        (build / 'compile_commands.json').write_text(json.dumps([command]))
        try:
            audit.audit(build, SDK.resolve())
        except ValueError as error:
            assert 'G1_HEADER_REFUSED' in str(error), error
        else:
            raise AssertionError(f'{name}: SDK auditor accepted forbidden compiler dependencies')
        report = json.loads((build / 'header-audit.json').read_text())
        assert report['missing_headers'] if name == 'missing_critical' else report['foreign_headers'], report
        assert name == 'missing_critical' or str((second / 'systemc').resolve()) in report['foreign_headers'], report
        print(f'HEADER_REFUSAL_PASS {name}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    (build / 'wrapper-result.json').unlink(missing_ok=True)
    before, libraries = source_pins(), library_pins()
    configure = ['-S', ROOT, '-G', 'Unix Makefiles', f'-DCMAKE_MAKE_PROGRAM={MAKE}',
                 '-DCMAKE_CXX_COMPILER=/usr/bin/g++', f'-DKALAM_PYTHON={PYTHON}']
    run([CMAKE, *configure, '-B', build])
    run([CMAKE, '--build', build, '--target', 'kalam_wrapper_test', '-j', '4'])
    ctest_report = ctest_checks(build)
    with tempfile.TemporaryDirectory(prefix='kalam-wrapper-negatives-') as tmp:
        scratch = Path(tmp)
        # A byte-identical copy of the pinned CMake at another path, as a second installation would
        # be. It runs, so the guard's identity comparison is exercised rather than a missing-file
        # path, and the check needs no CMake from the host.
        foreign_cmake = scratch / 'foreign-cmake'
        shutil.copytree(CMAKE.parents[1], foreign_cmake, symlinks=True)
        run([foreign_cmake / 'tool_bin/cmake', '--version'], marker='cmake version 4.4.5', quiet=True)
        run([foreign_cmake / 'tool_bin/cmake', *configure, '-B', scratch / 'foreign-cmake-build'],
            expected=1, marker='KALAM_PIN_REFUSED')
        header_negatives(scratch)
        # A byte-identical copy of each SDK library, under the SONAME the executable needs, in a
        # directory searched before the SDK: only its path differs, and that must be refused.
        for kind, library, soname in (('systemc', 'libsystemc.so.3.0.2', 'libsystemc.so.3.0'),
                                      ('cci', 'libcci.so.1.0.2', 'libcci.so.1.0')):
            foreign = scratch / ('foreign-' + kind)
            foreign.mkdir()
            shutil.copy2(SDK / 'lib' / library, foreign / soname)
            env = dict(os.environ, LD_LIBRARY_PATH=f'{foreign}:{SDK / "lib"}')
            run([build / 'kalam_wrapper_test', 'lt1'], expected=1, marker='KALAM_RUNTIME_LIBRARY_REFUSED', env=env)
    run([PYTHON, '-B', ROOT / 'tests/platform/mutations.py', '--build-dir', build], marker='WRAPPER_MUTATIONS_PASS 13')
    assert source_pins() == before, 'source/dependency changed during proof; rerun on stable bytes'
    assert library_pins() == libraries, 'SDK library changed during proof'
    report = dict(result='WRAPPER_CHECKS_PASS', scope='UT/LT CPU and platform skeleton; explicit test targets',
                  binary_sha256=hashlib.sha256((build / 'kalam_wrapper_test').read_bytes()).hexdigest(),
                  source_sha256=before, sdk_library_sha256=libraries, ctest=ctest_report)
    (build / 'wrapper-result.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report), flush=True)


if __name__ == '__main__':
    main()
