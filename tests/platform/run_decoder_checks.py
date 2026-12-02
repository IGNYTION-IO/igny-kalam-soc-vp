#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_decoder_checks.py
# Created     : 2026-11-26
# Description : Build and prove the decoded platform graph.
# =============================================================================
"""Prove the real UT/LT decoded graph; missing models remain explicit refusals."""
import argparse
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET

import run_memory_checks as memory_proof
from ip_mutations import compile_consumer

ROOT = memory_proof.ROOT
common = memory_proof.common
CASES = ('ut', 'lt1', 'lt16', 'ut_memory', 'lt16_memory', 'ut_hold', 'lt16_hold',
         'ut_reset', 'lt16_reset', 'ut_unavailable', 'lt16_unavailable')


def source_pins():
    pins = memory_proof.source_pins()
    for directory in ('ip/ksb_decoder', 'ip/simctl'):
        for path in (ROOT / directory).rglob('*'):
            if path.is_file(): pins[str(path.relative_to(ROOT))] = hashlib.sha256(path.read_bytes()).hexdigest()
    return dict(sorted(pins.items()))


def ctest_checks(build):
    junit = build / 'platform-decoder-ctest.xml'
    junit.unlink(missing_ok=True)
    selection = [common.CTEST, '--test-dir', build, '-L', '^platform-decoder$']
    inventory = json.loads(common.run([*selection, '--show-only=json-v1'], quiet=True))['tests']
    expected = {'platform_decoder_' + case: [str(build / 'kalam_decoder_test'), case] for case in CASES}
    assert len(inventory) == len(expected) and {t['name'] for t in inventory} == set(expected), 'PLATFORM_DECODER_INVENTORY_REFUSED'
    for test in inventory:
        assert test['command'] == expected[test['name']], f'PLATFORM_DECODER_COMMAND_REFUSED: {test}'
    common.run([*selection, '--no-tests=error', '--output-on-failure', '--output-junit', junit])
    tests = ET.parse(junit).getroot().findall('testcase')
    assert len(tests) == len(expected) and {t.get('name') for t in tests} == set(expected), 'PLATFORM_DECODER_EXECUTION_REFUSED'
    assert all(t.get('status') == 'run' and all(t.find(tag) is None for tag in ('failure', 'error', 'skipped'))
               for t in tests), 'PLATFORM_DECODER_EXECUTION_REFUSED'
    return dict(commands=expected, executed_tests=sorted(t.get('name') for t in tests),
                junit_sha256=hashlib.sha256(junit.read_bytes()).hexdigest())


def variant_check(build):
    output = build / 'decoder-variant'
    output.mkdir(parents=True, exist_ok=True)
    defaults = json.loads((ROOT / 'spec/generated/manifest.json').read_text())['defaults']['soc.instances']
    instances = [dict(r, slot=6) if r['name'] == 'soc.gpio0' else r for r in defaults]
    instances.append(dict(name='soc.gpio1', ip='gpio', slot=0))
    config = output / 'config.json'
    config.write_text(json.dumps({'parameters': {'soc.imem_bytes': 256, 'soc.dmem_bytes': 512,
                                                 'soc.instances': instances}}) + '\n')
    common.run([common.PYTHON, '-B', ROOT / 'spec/generate.py', '--config', config, '--out', output])
    manifest = json.loads((output / 'spec/generated/manifest.json').read_text())
    assert manifest['variant'] and manifest['values']['soc.imem_bytes'] == 256 and manifest['values']['soc.dmem_bytes'] == 512
    assert sorted(manifest['values']['soc.instances'], key=lambda r: r['name']) == sorted(instances, key=lambda r: r['name'])
    binary = compile_consumer(build, 'tests/platform/decoder/main.cpp', 'kalam_decoder_test', output / 'consumer',
                              includes=(output / 'spec/generated/include',), audit=True)
    for case in ('ut', 'lt16', 'lt16_memory', 'lt16_hold', 'lt16_unavailable'):
        common.run([binary, case], marker='PLATFORM_DECODER_PASS ' + case)
    return dict(config_sha256=manifest['config_sha256'], variant=True, imem_bytes=256, dmem_bytes=512,
                gpio_slots={'soc.gpio0': 6, 'soc.gpio1': 0},
                binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    receipt = build / 'platform-decoder-result.json'
    receipt.unlink(missing_ok=True)
    before, libraries = source_pins(), common.library_pins()
    common.run([common.CMAKE, '-S', ROOT, '-B', build, '-G', 'Unix Makefiles',
                f'-DCMAKE_MAKE_PROGRAM={common.MAKE}', '-DCMAKE_CXX_COMPILER=/usr/bin/g++', f'-DKALAM_PYTHON={common.PYTHON}'])
    common.run([common.CMAKE, '--build', build, '--target', 'kalam_decoder_test', '-j', '4'])
    tests = ctest_checks(build)
    variant = variant_check(build)
    common.run([common.PYTHON, '-B', ROOT / 'tests/platform/decoder_mutations.py', '--build-dir', build],
               marker='PLATFORM_DECODER_MUTATIONS_PASS 8')
    common.run([common.PYTHON, '-B', ROOT / 'tests/platform/test_decoder_inventory.py'])
    assert source_pins() == before, 'source/dependency changed during decoded graph proof'
    assert common.library_pins() == libraries, 'SDK changed during decoded graph proof'
    report = dict(result='PLATFORM_DECODER_CHECKS_PASS',
                  scope='real CPU/IMEM/DMEM/decoder/GPIO/counters; constructed simctl but no EXIT exercised; no ELF/full-SoC result',
                  source_sha256=before, sdk_library_sha256=libraries, ctest=tests, variant=variant,
                  binary_sha256=hashlib.sha256((build / 'kalam_decoder_test').read_bytes()).hexdigest())
    receipt.write_text(json.dumps(report, indent=2) + '\n')
    print('PLATFORM_DECODER_CHECKS_PASS', flush=True)


if __name__ == '__main__':
    main()
