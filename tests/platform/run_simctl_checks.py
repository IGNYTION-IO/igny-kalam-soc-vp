#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_simctl_checks.py
# Created     : 2026-11-27
# Description : Build and prove CPU EXIT and PUTC through simulation control.
# =============================================================================
"""Prove actual CPU EXIT/PUTC and host timing with delivered UT/LT IP."""
import argparse
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET

import run_decoder_checks as decoder_proof
from ip_mutations import compile_consumer

ROOT = decoder_proof.ROOT
common = decoder_proof.common
CASES = ('ut', 'lt1', 'lt16', 'ut_fail', 'lt16_fail', 'ut_alias', 'lt16_alias', 'ut_hold', 'lt16_hold',
         'ut_reset', 'lt16_reset', 'ut_halt', 'lt16_halt', 'ut_budget', 'lt16_budget', 'host_timing', 'host_final_drain', 'lt_cancel')


def ctest_checks(build):
    junit = build / 'platform-simctl-ctest.xml'
    junit.unlink(missing_ok=True)
    selection = [common.CTEST, '--test-dir', build, '-L', '^platform-simctl$']
    tests = json.loads(common.run([*selection, '--show-only=json-v1'], quiet=True))['tests']
    expected = {'platform_simctl_' + case: [str(build / 'kalam_simctl_integration_test'), case] for case in CASES}
    assert len(tests) == len(expected) and {t['name'] for t in tests} == set(expected), 'PLATFORM_SIMCTL_INVENTORY_REFUSED'
    for test in tests:
        assert test['command'] == expected[test['name']], f'PLATFORM_SIMCTL_COMMAND_REFUSED: {test}'
    common.run([*selection, '--no-tests=error', '--output-on-failure', '--output-junit', junit])
    cases = ET.parse(junit).getroot().findall('testcase')
    assert len(cases) == len(expected) and {c.get('name') for c in cases} == set(expected), 'PLATFORM_SIMCTL_EXECUTION_REFUSED'
    assert all(c.get('status') == 'run' and all(c.find(tag) is None for tag in ('failure', 'error', 'skipped'))
               for c in cases), 'PLATFORM_SIMCTL_EXECUTION_REFUSED'
    return dict(commands=expected, executed_tests=sorted(c.get('name') for c in cases),
                junit_sha256=hashlib.sha256(junit.read_bytes()).hexdigest())


def variant_check(build):
    output = build / 'simctl-variant'
    output.mkdir(exist_ok=True)
    defaults = json.loads((ROOT / 'spec/generated/manifest.json').read_text())['defaults']['soc.instances']
    instances = [dict(r, slot=6) if r['name'] == 'soc.simctl0' else r for r in defaults]
    instances.append(dict(name='soc.simctl1', ip='simctl', slot=7))
    config = output / 'config.json'
    config.write_text(json.dumps({'parameters': {'soc.imem_bytes': 256, 'soc.dmem_bytes': 512,
                                                 'soc.instances': instances}}) + '\n')
    common.run([common.PYTHON, '-B', ROOT / 'spec/generate.py', '--config', config, '--out', output])
    manifest = json.loads((output / 'spec/generated/manifest.json').read_text())
    assert manifest['variant'] and manifest['values']['soc.imem_bytes'] == 256 and manifest['values']['soc.dmem_bytes'] == 512
    assert sorted(manifest['values']['soc.instances'], key=lambda r: r['name']) == sorted(instances, key=lambda r: r['name'])
    binary = compile_consumer(build, 'tests/platform/simctl/main.cpp', 'kalam_simctl_integration_test', output / 'consumer',
                              includes=(output / 'spec/generated/include',), audit=True)
    for case in ('ut', 'lt16_alias', 'lt16_fail', 'ut_secondary', 'lt16_alias_secondary'):
        common.run([binary, case], marker='PLATFORM_SIMCTL_PASS ' + case)
    return dict(config_sha256=manifest['config_sha256'], variant=True, imem_bytes=256, dmem_bytes=512,
                simctl_slots={'soc.simctl0': 6, 'soc.simctl1': 7},
                binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    receipt = build / 'platform-simctl-result.json'
    receipt.unlink(missing_ok=True)
    before, libraries = decoder_proof.source_pins(), common.library_pins()
    common.run([common.CMAKE, '-S', ROOT, '-B', build, '-G', 'Unix Makefiles',
                f'-DCMAKE_MAKE_PROGRAM={common.MAKE}', '-DCMAKE_CXX_COMPILER=/usr/bin/g++', f'-DKALAM_PYTHON={common.PYTHON}'])
    common.run([common.CMAKE, '--build', build, '--target', 'kalam_simctl_integration_test', '-j', '4'])
    tests = ctest_checks(build)
    variant = variant_check(build)
    common.run([common.PYTHON, '-B', ROOT / 'tests/platform/simctl_mutations.py', '--build-dir', build],
               marker='PLATFORM_SIMCTL_MUTATIONS_PASS 12')
    common.run([common.PYTHON, '-B', ROOT / 'tests/platform/test_simctl_inventory.py'])
    assert decoder_proof.source_pins() == before, 'source/dependency changed during simulation-control proof'
    assert common.library_pins() == libraries, 'SDK changed during simulation-control proof'
    report = dict(result='PLATFORM_SIMCTL_CHECKS_PASS',
                  scope='real CPU/IMEM/DMEM/decoder/GPIO/counters/simctl EXIT and PUTC; partial peripheral inventory; no ELF/session/reference result',
                  source_sha256=before, sdk_library_sha256=libraries, ctest=tests, variant=variant,
                  binary_sha256=hashlib.sha256((build / 'kalam_simctl_integration_test').read_bytes()).hexdigest())
    receipt.write_text(json.dumps(report, indent=2) + '\n')
    print('PLATFORM_SIMCTL_CHECKS_PASS', flush=True)


if __name__ == '__main__':
    main()
