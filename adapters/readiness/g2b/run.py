#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run.py
# Created     : 2026-11-13
# Description : Prove an RTL to SystemC/TLM to RTL combinational return before capture.
# =============================================================================
"""Prove an RTL -> SystemC/TLM -> RTL combinational return before capture."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('systemc-root', 'verilator', 'make', 'cxx', 'build-dir'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    source = Path(__file__).resolve().parent
    sdk = args.systemc_root.resolve()
    build = args.build_dir.resolve()
    tools = {name: getattr(args, name).resolve() for name in ('verilator', 'make', 'cxx')}
    managed = (Path.home() / 'Crucible/tools').resolve()
    for name, path in tools.items():
        if not path.is_file():
            parser.error(f'missing selected {name}: {path}')
        if name != 'cxx' and not path.is_relative_to(managed):
            parser.error(f'{name} must come from the installed Crucible tools tree')
    if not sdk.is_relative_to(managed) or not (sdk / 'include/systemc').is_file() \
            or not (sdk / 'lib/libsystemc.so').is_file():
        parser.error('select a complete SystemC SDK from the installed Crucible tools tree')
    if not build.is_relative_to(Path('/tmp')) or build.exists():
        parser.error('build directory must be new and under /tmp')
    build.mkdir(parents=True)
    env = os.environ.copy()
    env.update(SYSTEMC_INCLUDE=str(sdk / 'include'), SYSTEMC_LIBDIR=str(sdk / 'lib'))
    report = dict(scope='private_combinational_boundary_readiness_only', source_baseline='Spec v1.2', source_hashes={
        p.name: digest(p) for p in source.iterdir() if p.is_file()},
        tool_paths={k: str(v) for k, v in tools.items()},
        tool_file_hashes={k: digest(v) for k, v in tools.items()},
        systemc_root=str(sdk), commands=[], runs=[])

    def command(argv):
        argv = [str(x) for x in argv]
        result = subprocess.run(argv, text=True, capture_output=True, env=env, timeout=60)
        report['commands'].append(dict(argv=argv, returncode=result.returncode,
                                       stdout=result.stdout, stderr=result.stderr))
        if result.returncode:
            raise RuntimeError(f'command failed: {argv[0]}\n{result.stdout}\n{result.stderr}')
        if 'warning:' in result.stdout.lower() + result.stderr.lower() or '%Warning' in result.stderr:
            raise RuntimeError(f'warning in selected build command: {argv[0]}\n{result.stdout}\n{result.stderr}')
        return result.stdout

    try:
        report['versions'] = {k: command([p, '--version']).splitlines()[0] for k, p in tools.items()}
        if not report['versions']['verilator'].startswith('Verilator 5.052 ') \
                or report['versions']['make'] != 'GNU Make 4.4.1':
            raise RuntimeError('required tool pins: Verilator 5.052 and Make 4.4.1')
        version_header = sdk / 'include/sysc/kernel/sc_ver.h'
        if '#define SYSTEMC_3_0_2' not in version_header.read_text():
            raise RuntimeError('required SystemC pin is 3.0.2')
        report['systemc_header_sha256'] = digest(version_header)
        command([tools['verilator'], '--sc', '--pins-sc-uint', '-Wall', '--top-module', 'kalam_bus_probe',
                 '--prefix', 'Vg2b_probe', '--Mdir', build, '-CFLAGS', '-std=c++17',
                 '-LDFLAGS', '-Wl,-rpath,' + str(sdk / 'lib'), '--exe',
                 source / 'main.cpp', source / 'kalam_bus_probe.sv'])
        command([tools['make'], '-C', build, '-f', 'Vg2b_probe.mk', '-j2', 'CXX=' + str(tools['cxx']),
                 'SYSTEMC_INCLUDE=' + str(sdk / 'include'), 'SYSTEMC_LIBDIR=' + str(sdk / 'lib')])
        executable = build / 'Vg2b_probe'
        linked = command(['/usr/bin/ldd', executable])
        kernels = [line for line in linked.splitlines() if 'libsystemc' in line]
        if len(kernels) != 1 or '=>' not in kernels[0]:
            raise RuntimeError('expected exactly one dynamically linked SystemC kernel')
        kernel = Path(kernels[0].split('=>', 1)[1].strip().split()[0]).resolve()
        if kernel != (sdk / 'lib/libsystemc.so').resolve():
            raise RuntimeError('runtime SystemC kernel is not from the selected SDK')
        report['linked_kernel'] = str(kernel)
        report['kernel_sha256'] = digest(kernel)
        report['executable_sha256'] = digest(executable)
        cases = [
            ([], 0, 'G2B_PASS'),
            (['--reverse-order'], 0, 'G2B_PASS'),
            (['--base', '0xffffff00'], 0, 'G2B_PASS'),
            (['--base', '0xffffff00', '--reverse-order'], 0, 'G2B_PASS'),
            (['--stale-response'], 1, 'CAPTURE_MISMATCH'),
            (['--skip-update'], 1, 'CAPTURE_MISMATCH'),
            (['--constant-return'], 1, 'CAPTURE_MISMATCH'),
            (['--unbound-return'], 1, 'ELABORATION_ERROR'),
            (['--wrong-expectation'], 1, 'CAPTURE_MISMATCH'),
        ]
        for options, expected_exit, marker in cases:
            result = subprocess.run([str(executable), *options], text=True, capture_output=True, timeout=15)
            combined = result.stdout + result.stderr
            report['runs'].append(dict(options=options, returncode=result.returncode,
                                       stdout=result.stdout, stderr=result.stderr))
            if result.returncode != expected_exit or marker not in combined:
                raise RuntimeError(f'unexpected case: {options}\n{combined}')
            if '--unbound-return' in options and ('E109' not in combined or 'G2B_PASS' in combined):
                raise RuntimeError('unbound return must fail at elaboration with E109')
            if 'SystemC 3.0.2-' not in result.stdout:
                raise RuntimeError('runtime kernel did not identify SystemC 3.0.2')
            print(f'{options or ["default"]}: exit={result.returncode} expected={expected_exit}')
            print(next(line for line in combined.splitlines() if marker in line))
        report['result'] = 'G2B_PROBE_PASSED'
        print('kernel=' + str(kernel))
        return 0
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        report.update(result='G2B_PROBE_FAILED', failure=str(error))
        print(error, file=sys.stderr)
        return 1
    finally:
        (build / 'evidence.json').write_text(json.dumps(report, indent=2) + '\n')
        print('evidence=' + str(build / 'evidence.json'))


if __name__ == '__main__':
    sys.exit(main())
