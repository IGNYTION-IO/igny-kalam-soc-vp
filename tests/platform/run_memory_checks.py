#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_memory_checks.py
# Created     : 2026-11-26
# Description : Build and prove backdoor boot and the Harvard memories.
# =============================================================================
"""Prove backdoor boot and real Harvard memories; no decoder/simctl/ELF claim."""
import argparse
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET

import run_ip_checks as ip_proof
from ip_mutations import compile_consumer

ROOT = ip_proof.ROOT
common = ip_proof.common
CASES = ('ut', 'lt1', 'lt16', 'ut_hold', 'lt16_hold', 'ut_reset', 'lt16_reset',
         'validation', 'missing', 'budget', 'param_mismatch', 'late_profile', 'late_quantum',
         'short', 'wrong_window', 'typed', 'status', 'timed', 'imem_mismatch', 'late_clock')


def source_pins():
    pins = ip_proof.source_pins()
    for path in (ROOT / 'ip/memory').rglob('*'):
        if path.is_file(): pins[str(path.relative_to(ROOT))] = hashlib.sha256(path.read_bytes()).hexdigest()
    return dict(sorted(pins.items()))


def ctest_checks(build):
    junit = build / 'platform-memory-ctest.xml'
    junit.unlink(missing_ok=True)
    selection = [common.CTEST, '--test-dir', build, '-L', '^platform-memory$']
    inventory = json.loads(common.run([*selection, '--show-only=json-v1'], quiet=True))['tests']
    expected = {'platform_memory_' + case: [str(build / 'kalam_memory_test'), case] for case in CASES}
    assert len(inventory) == len(expected) and {t['name'] for t in inventory} == set(expected), 'PLATFORM_MEMORY_INVENTORY_REFUSED'
    for test in inventory:
        assert test['command'] == expected[test['name']], f'PLATFORM_MEMORY_COMMAND_REFUSED: {test}'
    common.run([*selection, '--no-tests=error', '--output-on-failure', '--output-junit', junit])
    tests = ET.parse(junit).getroot().findall('testcase')
    assert len(tests) == len(expected) and {t.get('name') for t in tests} == set(expected), 'PLATFORM_MEMORY_EXECUTION_REFUSED'
    assert all(t.get('status') == 'run' and all(t.find(tag) is None for tag in ('failure', 'error', 'skipped'))
               for t in tests), 'PLATFORM_MEMORY_EXECUTION_REFUSED'
    return dict(commands=expected, executed_tests=sorted(t.get('name') for t in tests),
                junit_sha256=hashlib.sha256(junit.read_bytes()).hexdigest())


def variant_check(build):
    output = build / 'memory-variant'
    output.mkdir(exist_ok=True)
    config = output / 'config.json'
    config.write_text(json.dumps({'parameters': {'soc.imem_bytes': 256, 'soc.dmem_bytes': 512}}) + '\n')
    common.run([common.PYTHON, '-B', ROOT / 'spec/generate.py', '--config', config, '--out', output])
    manifest = json.loads((output / 'spec/generated/manifest.json').read_text())
    assert manifest['variant'] and manifest['values']['soc.imem_bytes'] == 256 and manifest['values']['soc.dmem_bytes'] == 512
    binary = compile_consumer(build, 'tests/platform/memory/main.cpp', 'kalam_memory_test', output / 'consumer',
                              includes=(output / 'spec/generated/include',), audit=True)
    common.run([binary, 'lt16'], marker='PLATFORM_MEMORY_PASS lt16')
    return dict(config_sha256=manifest['config_sha256'], variant=True,
                imem_bytes=256, dmem_bytes=512, binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    receipt = build / 'platform-memory-result.json'
    receipt.unlink(missing_ok=True)
    before, libraries = source_pins(), common.library_pins()
    common.run([common.CMAKE, '-S', ROOT, '-B', build, '-G', 'Unix Makefiles',
                f'-DCMAKE_MAKE_PROGRAM={common.MAKE}', '-DCMAKE_CXX_COMPILER=/usr/bin/g++', f'-DKALAM_PYTHON={common.PYTHON}'])
    common.run([common.CMAKE, '--build', build, '--target', 'kalam_memory_test', '-j', '4'])
    tests = ctest_checks(build)
    variant = variant_check(build)
    common.run([common.PYTHON, '-B', ROOT / 'tests/platform/memory_mutations.py', '--build-dir', build],
               marker='PLATFORM_MEMORY_MUTATIONS_PASS 14')
    assert source_pins() == before, 'source/dependency changed during memory proof'
    assert common.library_pins() == libraries, 'SDK changed during memory proof'
    report = dict(result='PLATFORM_MEMORY_CHECKS_PASS', scope='CPU/IMEM/DMEM, backdoor boot; fixture DMEM forwarding; no decoder/simctl/ELF',
                  source_sha256=before, sdk_library_sha256=libraries, ctest=tests, variant=variant,
                  binary_sha256=hashlib.sha256((build / 'kalam_memory_test').read_bytes()).hexdigest())
    receipt.write_text(json.dumps(report, indent=2) + '\n')
    print('PLATFORM_MEMORY_CHECKS_PASS', flush=True)


if __name__ == '__main__':
    main()
