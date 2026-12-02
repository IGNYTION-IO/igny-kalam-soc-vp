#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run.py
# Created     : 2026-11-13
# Description : Prove one Verilated fixture beside a stand-in on one SystemC clock.
# =============================================================================
"""Prove one Verilated fixture beside a CX stand-in on one SystemC clock."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--systemc-root', required=True, type=Path)
    parser.add_argument('--verilator', required=True, type=Path)
    parser.add_argument('--make', required=True, type=Path)
    parser.add_argument('--cxx', required=True, type=Path)
    parser.add_argument('--build-dir', required=True, type=Path)
    args = parser.parse_args()
    source = Path(__file__).resolve().parent
    build = args.build_dir.resolve()
    sdk = args.systemc_root.resolve()
    tools = {k: str(getattr(args, k).resolve()) for k in ('verilator', 'make', 'cxx')}
    for path in tools.values():
        if not Path(path).is_file():
            parser.error(f'missing explicitly selected tool: {path}')
    if not (sdk / 'include/systemc').is_file() or not (sdk / 'lib/libsystemc.so').is_file():
        parser.error('selected SystemC SDK is incomplete')
    if not build.is_relative_to(Path('/tmp')):
        parser.error('the readiness build directory must be under /tmp')
    build.mkdir(parents=True, exist_ok=False)
    report = dict(scope='shared_clock_tool_readiness_only', tools=tools, systemc_root=str(sdk),
                  source_hashes={p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                                 for p in source.iterdir() if p.is_file()}, commands=[], runs=[])
    build_env = os.environ.copy()
    build_env.update(SYSTEMC_INCLUDE=str(sdk / 'include'), SYSTEMC_LIBDIR=str(sdk / 'lib'))

    def command(argv, *, timeout=60):
        result = subprocess.run([str(x) for x in argv], text=True, capture_output=True, timeout=timeout,
                                env=build_env)
        report['commands'].append(dict(argv=[str(x) for x in argv], returncode=result.returncode,
                                       stdout=result.stdout, stderr=result.stderr))
        if result.returncode:
            raise RuntimeError(f'command failed: {argv[0]}\n{result.stdout}\n{result.stderr}')
        return result.stdout

    try:
        versions = {name: command([path, '--version']).splitlines()[0] for name, path in tools.items()}
        if not versions['verilator'].startswith('Verilator 5.052 '):
            raise RuntimeError('selected Verilator does not have the required 5.052 pin')
        if versions['make'] != 'GNU Make 4.4.1':
            raise RuntimeError('selected Make does not have the required 4.4.1 pin')
        report['versions'] = versions
        header = (sdk / 'include/sysc/kernel/sc_ver.h').read_text()
        if '#define SYSTEMC_3_0_2' not in header:
            raise RuntimeError('selected SystemC does not have the required 3.0.2 pin')
        command([tools['verilator'], '--sc', '--pins-sc-uint', '-Wall', '--top-module', 'kalam_clock_probe',
                 '--prefix', 'Vg2_probe', '--Mdir', build, '-CFLAGS', '-std=c++17',
                 '-LDFLAGS', '-Wl,-rpath,' + str(sdk / 'lib'), '--exe',
                 source / 'main.cpp', source / 'kalam_clock_probe.sv'])
        command([tools['make'], '-C', build, '-f', 'Vg2_probe.mk', '-j2',
                 'CXX=' + tools['cxx'], 'SYSTEMC_INCLUDE=' + str(sdk / 'include'),
                 'SYSTEMC_LIBDIR=' + str(sdk / 'lib')])
        executable = build / 'Vg2_probe'
        linked = command(['/usr/bin/ldd', executable])
        kernel_lines = [line for line in linked.splitlines() if 'libsystemc' in line]
        if len(kernel_lines) != 1 or '=>' not in kernel_lines[0]:
            raise RuntimeError('did not find exactly one dynamically linked SystemC kernel')
        linked_path = Path(kernel_lines[0].split('=>', 1)[1].strip().split()[0]).resolve()
        if linked_path != (sdk / 'lib/libsystemc.so').resolve():
            raise RuntimeError('runtime SystemC does not match the explicitly selected SDK')
        report['linked_kernel'] = str(linked_path)
        for options, expected, marker in [([], 0, 'G2_PASS'), (['--seed', '255'], 0, 'G2_PASS'),
                                           (['--inject-mismatch'], 1, 'MISMATCH'),
                                           (['--wrong-expectation'], 1, 'MISMATCH')]:
            result = subprocess.run([str(executable), *options], text=True, capture_output=True, timeout=15)
            report['runs'].append(dict(options=options, returncode=result.returncode,
                                       stdout=result.stdout, stderr=result.stderr))
            if result.returncode != expected or marker not in result.stdout + result.stderr:
                raise RuntimeError(f'unexpected fixture outcome: {options}')
            if 'SystemC 3.0.2-' not in result.stdout:
                raise RuntimeError('fixture runtime did not identify SystemC 3.0.2')
            print(f'{options or ["default"]}: exit={result.returncode} expected={expected}')
            print(next(line for line in (result.stdout + result.stderr).splitlines() if marker in line))
        report['result'] = 'G2_PROBE_PASSED'
        print(f'kernel={linked_path}')
        return 0
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        report['result'] = 'G2_PROBE_FAILED'
        report['failure'] = str(error)
        print(error, file=sys.stderr)
        return 1
    finally:
        (build / 'evidence.json').write_text(json.dumps(report, indent=2) + '\n')
        print('evidence=' + str(build / 'evidence.json'))


if __name__ == '__main__':
    sys.exit(main())
