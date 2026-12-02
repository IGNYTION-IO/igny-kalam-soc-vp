#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_ip_checks.py
# Created     : 2026-11-26
# Description : Build and prove GPIO and counters bound to the CPU.
# =============================================================================
"""Prove real CPU/GPIO/counter binding; fetch and forwarding remain explicit fixtures."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import xml.etree.ElementTree as ET

import run_checks as common

ROOT = common.ROOT
CASES = ('ut', 'ut_erased', 'lt1', 'lt16', 'ut_hold', 'lt1_hold', 'lt16_hold', 'ut_reset',
         'lt16_reset', 'ut_stop', 'ut_stop_reset', 'lt16_stop', 'fault', 'invalid_param', 'lt_rearm')


def source_pins():
    pins = common.source_pins()
    files = []
    for directory in ('platform', 'tests/platform', 'ip/common', 'ip/gpio', 'ip/counters',
                      'spec/generated'):
        files.extend(p for p in (ROOT / directory).rglob('*') if p.is_file())
    files += [ROOT / name for name in ('spec/emit.py', 'spec/configuration.py', 'spec/generate.py',
                                      'spec/regmap.yaml', 'spec/check_regmap.py',
                                      'spec/tests/test_identity.py', 'spec/tests/test_generation.py')]
    pins.update({str(p.relative_to(ROOT)): hashlib.sha256(p.read_bytes()).hexdigest() for p in files})
    return dict(sorted(pins.items()))


def ctest_checks(build):
    junit = build / 'platform-ip-ctest.xml'
    junit.unlink(missing_ok=True)
    selection = [common.CTEST, '--test-dir', build, '-L', '^platform-ip$']
    tests = json.loads(common.run([*selection, '--show-only=json-v1'], quiet=True))['tests']
    expected = {'platform_ip_' + case: [str(build / 'kalam_ip_binding_test'), case] for case in CASES}
    assert len(tests) == len(expected) and {t['name'] for t in tests} == set(expected), 'PLATFORM_IP_INVENTORY_REFUSED'
    for test in tests:
        assert test['command'] == expected[test['name']], f'PLATFORM_IP_COMMAND_REFUSED: {test}'
    common.run([*selection, '--no-tests=error', '--output-on-failure', '--output-junit', junit])
    cases = ET.parse(junit).getroot().findall('testcase')
    assert len(cases) == len(expected) and {c.get('name') for c in cases} == set(expected), 'PLATFORM_IP_EXECUTION_REFUSED'
    assert all(c.get('status') == 'run' and all(c.find(tag) is None for tag in ('skipped', 'failure', 'error'))
               for c in cases), 'PLATFORM_IP_EXECUTION_REFUSED'
    return dict(commands=expected, executed_tests=sorted(c.get('name') for c in cases),
                junit_sha256=hashlib.sha256(junit.read_bytes()).hexdigest())


def identity_checks(build, *, overlay=None):
    spec = importlib.util.spec_from_file_location('identity_sdk_audit', ROOT / 'adapters/readiness/g1/audit_headers.py')
    audit = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(audit)
    results = []
    for variant in (False, True):
        output = build / ('identity-variant' if variant else 'identity-default')
        output.mkdir(parents=True, exist_ok=True)
        config = output / 'config.json'
        config.write_text(json.dumps({'parameters': {'soc.dmem_bytes': 512}} if variant else {}) + '\n')
        common.run([common.PYTHON, '-B', ROOT / 'spec/generate.py', '--config', config, '--out', output])
        manifest = json.loads((output / 'spec/generated/manifest.json').read_text())
        binary = output / 'identity'
        main = ROOT / 'tests/platform/identity/main.cpp'
        command = ['/usr/bin/g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-pthread']
        if overlay:
            command += ['-I', str(overlay / 'platform/include')]
        command += ['-I', str(output / 'spec/generated/include')]
        for directory in ('platform/include', 'adapters/include', 'ip/common/include', 'spec/include'):
            command += ['-I', str(ROOT / directory)]
        command += ['-isystem', str(common.SDK / 'include'), f'-DKALAM_EXPECTED_SDK="{common.SDK}"',
                    str(main), '-L', str(common.SDK / 'lib'), f'-Wl,-rpath,{common.SDK / "lib"}',
                    '-lcci', '-lsystemc', '-ldl', '-o', str(binary)]
        (output / 'compile_commands.json').write_text(json.dumps([dict(directory=str(ROOT), file=str(main), arguments=command)]))
        audit.audit(output, common.SDK.resolve())
        common.run(command)
        common.run([binary, manifest['label'], manifest['config_sha256'], str(manifest['variant']).lower()],
                   marker='GENERATED_IDENTITY_PASS')
        results.append(dict(variant=variant, config_sha256=manifest['config_sha256'],
                            binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest()))
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    receipt = build / 'platform-ip-result.json'
    receipt.unlink(missing_ok=True)
    before, libraries = source_pins(), common.library_pins()
    common.run([common.CMAKE, '-S', ROOT, '-B', build, '-G', 'Unix Makefiles',
                f'-DCMAKE_MAKE_PROGRAM={common.MAKE}', '-DCMAKE_CXX_COMPILER=/usr/bin/g++',
                f'-DKALAM_PYTHON={common.PYTHON}'])
    common.run([common.CMAKE, '--build', build, '--target', 'kalam_ip_binding_test', '-j', '4'])
    tests = ctest_checks(build)
    identities = identity_checks(build)
    common.run([common.PYTHON, '-B', ROOT / 'tests/platform/ip_mutations.py', '--build-dir', build],
               marker='PLATFORM_IP_MUTATIONS_PASS 10')
    assert source_pins() == before, 'source/dependency changed during IP proof'
    assert common.library_pins() == libraries, 'SDK changed during IP proof'
    report = dict(result='PLATFORM_IP_CHECKS_PASS',
                  scope='CPU with real GPIO/counters; fixture fetch/forwarding/stop, no memory/decoder/simctl/ELF',
                  source_sha256=before, sdk_library_sha256=libraries, ctest=tests, identities=identities,
                  binary_sha256=hashlib.sha256((build / 'kalam_ip_binding_test').read_bytes()).hexdigest())
    receipt.write_text(json.dumps(report, indent=2) + '\n')
    print('PLATFORM_IP_CHECKS_PASS', flush=True)


if __name__ == '__main__':
    main()
