#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_checks.py
# Created     : 2026-11-27
# Description : Build and prove the Verilator wrappers, refusals and planted faults.
# =============================================================================
"""Fresh managed build, source/view refusals, tool pins, and isolated fault probes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
HOME_TOOLS = Path.home() / 'Crucible/tools'
CMAKE = HOME_TOOLS / 'cmake/4.4.5/tool_bin/cmake'
CTEST = HOME_TOOLS / 'cmake/4.4.5/tool_bin/ctest'
MAKE = HOME_TOOLS / 'make/4.4.1/tool_bin/make'
SDK = HOME_TOOLS / 'systemc/3.0.2/systemc'
PYTHON = Path.home() / 'Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require_no_host_cache(build):
    cache = (build / 'CMakeCache.txt').read_text()
    rules = '\n'.join(p.read_text() for p in build.rglob('build.make'))
    if any(line.startswith('OBJCACHE_PATH:') and line.split('=', 1)[-1] not in ('', 'OBJCACHE_PATH-NOTFOUND') for line in cache.splitlines()) or 'ccache' in rules:
        raise AssertionError('HOST_CACHE_REFUSED: generated compiler rules use ccache')


def require_foreign_header_refusal(code, output, binary):
    if code == 0 or 'KALAM_RTL_HEADERS_REFUSED' not in output or binary.exists():
        raise AssertionError('FOREIGN_HEADER_GUARD_MISSING: normal build must refuse before producing a consumer')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--mutations', action='store_true')
    args = parser.parse_args()
    base = args.build_dir.resolve()
    if base.parent != Path('/tmp') or not base.name.startswith('kalam-rtl-') or base.exists():
        parser.error('choose a new /tmp/kalam-rtl-* directory')
    if Path(sys.executable).resolve() != PYTHON.resolve():
        parser.error('use the managed Python 3.12.10 interpreter')
    base.mkdir()
    report = dict(commands=[], checks=[], scope='RTL wrapper test fixture', sources={})
    candidate_paths = [ROOT / 'cmake/KalamVerilator.cmake']
    candidate_paths += sorted((ROOT / 'adapters/verilator').rglob('*'))
    candidate_paths += sorted((ROOT / 'tests/rtl').rglob('*'))
    report['sources'] = {str(p.relative_to(ROOT)): sha(p) for p in candidate_paths if p.is_file()}

    def run(argv, expected=0, marker=None, env=None):
        argv = [str(x) for x in argv]
        result = subprocess.run(argv, text=True, capture_output=True, timeout=60, env=env)
        output = result.stdout + result.stderr
        report['commands'].append(dict(argv=argv, returncode=result.returncode, stdout=result.stdout, stderr=result.stderr))
        success = result.returncode == expected if expected is not None else result.returncode != 0
        if not success or (marker and marker not in output):
            raise AssertionError(f'command outcome: {argv}\n{output}')
        return output

    def record(name):
        report['checks'].append(name)
        print(name, flush=True)

    def configure(build, source=ROOT, extra=(), env=None):
        return run([CMAKE, '-S', source / 'tests/rtl', '-B', build,
                    '-DCMAKE_MAKE_PROGRAM=' + str(MAKE), '-DCMAKE_CXX_COMPILER=/usr/bin/g++',
                    '-DKALAM_PYTHON=' + str(PYTHON), *extra], env=env)

    def build(build):
        require_no_host_cache(build)
        output = run([CMAKE, '--build', build, '-j2'])
        if 'warning:' in output.lower() or 'cmake warning' in output.lower():
            raise AssertionError('build emitted a warning: ' + output)
        require_no_host_cache(build)

    def expect(build, case):
        return run([PYTHON, '-B', ROOT / 'tests/rtl/expect.py', '--binary', build / 'kalam_rtl_test', '--case', case])

    def scratch(name):
        tree = base / name / 'source'
        for path in candidate_paths + [ROOT / 'cmake/KalamSystemC.cmake', ROOT / 'adapters/include/kalam/adapters/sdk.hpp']:
            if path.is_file():
                dest = tree / path.relative_to(ROOT)
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, dest)
        return tree

    try:
        baseline = base / 'build'
        configure(baseline)
        build(baseline)
        run([CTEST, '--test-dir', baseline, '--output-on-failure'], marker='100% tests passed')
        record('BASELINE_PASS')
        linked = run(['/usr/bin/ldd', baseline / 'kalam_rtl_test'])
        for library in ('libsystemc', 'libcci'):
            lines = [line for line in linked.splitlines() if library in line]
            if len(lines) != 1 or not Path(lines[0].split('=>')[1].split()[0]).resolve().is_relative_to(SDK.resolve()):
                raise AssertionError('foreign or duplicate runtime: ' + linked)
        report['binary_sha256'] = sha(baseline / 'kalam_rtl_test')
        report['tool_sha256'] = {str(p): sha(p.resolve()) for p in (CMAKE, MAKE, PYTHON, HOME_TOOLS / 'verilator/5.052/tool_bin/verilator')}
        report['library_sha256'] = {str(p): sha(p.resolve()) for p in (SDK / 'lib/libsystemc.so', SDK / 'lib/libcci.so')}
        # Reversed construction must retain the exact same measured result.
        mixed = expect(baseline, 'mixed')
        reversed_output = expect(baseline, 'reversed')
        if [l for l in mixed.splitlines() if 'RTL_WRAPPER_PASS' in l] != [l for l in reversed_output.splitlines() if 'RTL_WRAPPER_PASS' in l]:
            raise AssertionError('construction-order dependence')
        record('ORDER_AND_RUNTIME_PINS_PASS')

        for missing, other in (('student', 'default'), ('model', 'student')):
            tree = scratch('missing-' + missing)
            (tree / f'tests/rtl/probe_{missing}.sv').unlink()
            missing_build = tree.parent / 'build'
            configure(missing_build, source=tree)
            build(missing_build)
            expect(missing_build, 'missing_' + missing)
            expect(missing_build, other)
            record('MISSING_' + missing.upper() + '_REFUSED_AT_ELABORATION')

        # Existing, runnable foreign installations exercise identity comparison,
        # rather than merely the guard's missing-file branch.
        foreign_tool = base / 'foreign-verilator'
        shutil.copytree(HOME_TOOLS / 'verilator/5.052', foreign_tool, symlinks=True)
        foreign_shim = foreign_tool / 'tool_bin/verilator'
        foreign_root = foreign_tool / 'verilator/share/verilator'
        run([foreign_shim, '--version'], marker='Verilator 5.052 ')
        run([PYTHON, '-B', ROOT / 'adapters/verilator/generate.py', '--description', ROOT / 'tests/rtl/probe.json',
             '--output-dir', base / 'foreign-generator', '--verilator', foreign_shim],
            expected=None, marker='KALAM_PIN_REFUSED')
        record('PIN_REFUSED_generator_existing_copy')
        for name, setting in (
            ('verilator', '-DKALAM_VERILATOR=' + str(foreign_shim)),
            ('verilator-bin', '-DVERILATOR_BIN=' + str(foreign_shim)),
            ('verilator-root', '-DVERILATOR_ROOT=' + str(foreign_root)),
            ('verilator-package', '-Dverilator_DIR=' + str(foreign_root)),
            ('make', '-DCMAKE_MAKE_PROGRAM=/usr/bin/make'),
            ('systemc', '-DKALAM_SYSTEMC_PREFIX=/usr'),
            ('python', '-DKALAM_PYTHON=/usr/bin/python3')):
            run([CMAKE, '-S', ROOT / 'tests/rtl', '-B', base / ('refuse-' + name),
                 '-DCMAKE_MAKE_PROGRAM=' + str(MAKE), '-DKALAM_PYTHON=' + str(PYTHON), setting],
                expected=None, marker='KALAM_PIN_REFUSED')
            record('PIN_REFUSED_' + name)
        poisoned = os.environ.copy()
        poisoned['VERILATOR_ROOT'] = str(foreign_root)
        run([CMAKE, '-S', ROOT / 'tests/rtl', '-B', base / 'refuse-env',
             '-DCMAKE_MAKE_PROGRAM=' + str(MAKE), '-DKALAM_PYTHON=' + str(PYTHON)],
            env=poisoned, expected=None, marker='KALAM_PIN_REFUSED')
        record('PIN_REFUSED_environment')

        # Same-byte libraries from a different directory must not pass admission.
        foreign = base / 'foreign-runtime'
        foreign.mkdir()
        for library, soname in (('libsystemc.so.3.0.2', 'libsystemc.so.3.0'), ('libcci.so.1.0.2', 'libcci.so.1.0')):
            shutil.copy2(SDK / 'lib' / library, foreign / soname)
        poisoned = os.environ.copy()
        poisoned['LD_LIBRARY_PATH'] = str(foreign)
        run([baseline / 'kalam_rtl_test'], env=poisoned, expected=2, marker='KALAM_RUNTIME_LIBRARY_REFUSED')
        record('FOREIGN_RUNTIME_REFUSED')

        # Give the actual header auditor a same-version header in an earlier search path.
        foreign_include = base / 'foreign-headers'
        shutil.copytree(SDK / 'include/sysc', foreign_include / 'sysc')
        configure(base / 'refuse-headers', extra=['-DCMAKE_CXX_FLAGS=-I' + str(foreign_include)])
        output = run([CMAKE, '--build', base / 'refuse-headers', '--target', 'kalam_rtl_test'],
            expected=None, marker='KALAM_RTL_HEADERS_REFUSED')
        require_foreign_header_refusal(report['commands'][-1]['returncode'], output, base / 'refuse-headers/kalam_rtl_test')
        record('SAME_VERSION_FOREIGN_HEADERS_REFUSED')

        if args.mutations:
            mutations = [
                ('wrong-edge', 'tests/rtl/probe_model.sv', '@(posedge clk_i)', '@(negedge clk_i)', 'default', 'WRAPPER_MISMATCH'),
                ('wrong-reset', 'tests/rtl/probe_model.sv', "value_o <= 8'h00", "value_o <= 8'h01", 'default', 'WRAPPER_MISMATCH'),
                ('wrong-student', 'tests/rtl/probe_student.sv', "+ 8'h01", "+ 8'h02", 'student', 'WRAPPER_MISMATCH'),
                ('lost-enable', 'tests/rtl/probe_model.sv', 'else if (enable_i)', 'else if (enable_i || step_i[0])', 'default', 'WRAPPER_MISMATCH'),
                ('lost-typo-guard', 'adapters/verilator/include/kalam/verilator/selection.hpp',
                 'if (preset.first.compare(0, prefix.size(), prefix) == 0)', 'if (false)', 'typo', 'RTL_WRAPPER_PASS'),
                ('lost-view-lock', 'adapters/verilator/include/kalam/verilator/selection.hpp',
                 'view.lock();', '// fault: selection left mutable', 'late_view', 'LATE_VIEW_GUARD_MISSING'),
                ('lost-checker', 'tests/rtl/main.cpp',
                 'const auto expected = golden_left ^ unsigned(wrong_expected && cycle == 11);',
                 'const auto expected = golden_left;', 'wrong_expected', 'RTL_WRAPPER_PASS'),
            ]
            for name, path, old, new, case, marker in mutations:
                tree = scratch('mut-' + name)
                file = tree / path
                original = file.read_text()
                if original.count(old) != 1:
                    raise AssertionError('mutation anchor changed: ' + name)
                file.write_text(original.replace(old, new))
                mutant_build = tree.parent / 'build'
                configure(mutant_build, source=tree)
                build(mutant_build)
                run([PYTHON, '-B', ROOT / 'tests/rtl/expect.py', '--binary', mutant_build / 'kalam_rtl_test', '--case', case],
                    expected=None, marker=marker)
                record('MUTANT_CAUGHT_' + name)
            for name, old, new, test in (
                ('lost-keyword', "and dtype.get('keyword') in ('logic', 'bit')", '', 'GeneratorTests.test_non_integral_ports_and_empty_provenance_are_refused'),
                ('lost-provenance', "isinstance(data['provenance'], str) and data['provenance'].strip()", 'True', 'GeneratorTests.test_non_integral_ports_and_empty_provenance_are_refused')):
                tree = scratch('mut-' + name)
                path = tree / 'adapters/verilator/generate.py'
                original = path.read_text()
                if original.count(old) != 1: raise AssertionError('mutation anchor changed: ' + name)
                path.write_text(original.replace(old, new))
                run([PYTHON, '-B', tree / 'tests/rtl/test_generator.py', test], expected=None, marker='AssertionError')
                record('MUTANT_CAUGHT_' + name)
        report['result'] = 'RTL_WRAPPER_CHECKS_PASS'
        print(report['result'], flush=True)
        return 0
    except (AssertionError, OSError, subprocess.SubprocessError) as error:
        report['result'] = 'RTL_WRAPPER_CHECKS_FAIL'
        report['error'] = str(error)
        print(error, file=sys.stderr)
        return 1
    finally:
        (base / 'evidence.json').write_text(json.dumps(report, indent=2) + '\n')
        print('evidence=' + str(base / 'evidence.json'), flush=True)


if __name__ == '__main__':
    raise SystemExit(main())
