#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_checks.py
# Created     : 2026-11-27
# Description : Prove the KSB pin adapter and its planted faults.
# =============================================================================
"""Prove the KSB adapter and planted faults against a pinned source tree."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
TOOLS = Path.home() / 'Crucible/tools'
CMAKE = TOOLS / 'cmake/4.4.5/tool_bin/cmake'
CTEST = TOOLS / 'cmake/4.4.5/tool_bin/ctest'
MAKE = TOOLS / 'make/4.4.1/tool_bin/make'
SDK = TOOLS / 'systemc/3.0.2/systemc'
PYTHON = Path.home() / 'Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3'


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build-dir', type=Path, required=True)
    p.add_argument('--mutations', action='store_true')
    args = p.parse_args()
    base = args.build_dir.resolve()
    if base.parent != Path('/tmp') or not base.name.startswith('kalam-rtl-') or base.exists():
        p.error('choose a new /tmp/kalam-rtl-* directory')
    if Path(sys.executable).resolve() != PYTHON.resolve():
        p.error('use the managed Python 3.12.10 interpreter')
    base.mkdir()
    sources = {str(f.relative_to(ROOT)): sha(f) for tree in ('ip', 'spec/include', 'spec/generated', 'adapters/ksb_pins', 'adapters/verilator', 'tests/rtl', 'cmake')
               for f in (ROOT / tree).rglob('*') if f.is_file()}
    report = dict(scope='word-aligned KSB to UT/LT GPIO and counters', sources=sources, commands=[], checks=[])

    def run(argv, code=0, marker=None, env=None):
        result = subprocess.run([str(x) for x in argv], capture_output=True, text=True, timeout=60, env=env)
        report['commands'].append(dict(argv=[str(x) for x in argv], code=result.returncode, stdout=result.stdout, stderr=result.stderr))
        output = result.stdout + result.stderr
        if result.returncode != code or (marker and marker not in output):
            raise AssertionError(f'command failed: {argv}\n{output}')
        return output

    def record(name):
        report['checks'].append(name)
        print(name, flush=True)

    def configure(tree, build, extra=()):
        return run([CMAKE, '-S', tree / 'tests/rtl/pins', '-B', build, '-DCMAKE_MAKE_PROGRAM=' + str(MAKE),
                    '-DCMAKE_CXX_COMPILER=/usr/bin/g++', '-DKALAM_PYTHON=' + str(PYTHON), *extra])

    def build(build, *targets):
        argv = [CMAKE, '--build', build, '-j2']
        if targets: argv += ['--target', *targets]
        output = run(argv)
        if 'warning:' in output.lower() or 'cmake warning' in output.lower():
            raise AssertionError('unexpected compiler warning')

    try:
        baseline = base / 'build'
        configure(ROOT, baseline)
        build(baseline)
        listing = json.loads(run([CTEST, '--test-dir', baseline, '--show-only=json-v1']))
        expected = {'rtl_ksb_' + c for c in ('write', 'both', 'reset', 'hold', 'halt', 'partial', 'unaligned', 'changed', 'peek_mismatch', 'peek_refused', 'peek_throw', 'control_mismatch', 'unpublished', 'phase', 'gpio_lt', 'gpio_lt_reverse', 'gpio_ut', 'gpio_ut_reverse', 'counter_lt', 'counter_lt_reverse', 'counter_ut', 'counter_ut_reverse')}
        if {t['name'] for t in listing['tests']} != expected:
            raise AssertionError('missing or unexpected KSB tests')
        run([CTEST, '--test-dir', baseline, '--output-on-failure'], marker='100% tests passed')
        record('KSB_BASELINE_AND_EXACT_TEST_INVENTORY_PASS')
        for exe in ('kalam_ksb_test', 'kalam_ksb_rtl'):
            linked = run(['/usr/bin/ldd', baseline / exe])
            for lib in ('libsystemc', 'libcci'):
                selected = [line for line in linked.splitlines() if lib in line]
                if len(selected) != 1 or not Path(selected[0].split('=>')[1].split()[0]).resolve().is_relative_to(SDK.resolve()):
                    raise AssertionError('foreign or duplicate runtime')
        report['binaries'] = {f: sha(baseline / f) for f in ('kalam_ksb_test', 'kalam_ksb_rtl')}
        record('KSB_HEADERS_AND_RUNTIME_PINNED')

        if args.mutations:
            mutant = base / 'mutant-source'
            # Copy the standalone build inputs only.
            for path in ('adapters', 'cmake', 'ip', 'spec/include', 'spec/generated', 'tests/rtl'):
                shutil.copytree(ROOT / path, mutant / path, ignore=shutil.ignore_patterns('__pycache__'))
            mutant_build = base / 'mutant-build'
            configure(mutant, mutant_build)
            build(mutant_build)
            header = mutant / 'adapters/ksb_pins/include/kalam/adapters/ksb_pins.hpp'
            original = header.read_text()
            faults = [
                ('lost-lt-stage', 'if (lt_) transport(*pending_);', 'if (false) transport(*pending_);', 'kalam_ksb_rtl', 'gpio_lt'),
                ('lost-ut-commit', 'if (ut_) transport(*pending_);', 'if (false) transport(*pending_);', 'kalam_ksb_rtl', 'gpio_ut'),
                ('early-ut-commit', 'if (lt_) transport(*pending_);', 'transport(*pending_);', 'kalam_ksb_rtl', 'counter_ut'),
                ('duplicate-transaction', 'if (lt_) transport(*pending_);', 'if (lt_) { transport(*pending_); transport(*pending_); }', 'kalam_ksb_rtl', 'gpio_lt'),
                ('lost-reset-guard', '|| !ctrl.rst_n ||', '||', 'kalam_ksb_test', 'reset'),
                ('lost-hold-guard', '|| ctrl.boot_hold ||', '||', 'kalam_ksb_test', 'hold'),
                ('lost-halt-guard', '|| halted.read()) {', ') {', 'kalam_ksb_test', 'halt'),
                ('lost-frame-check', 'if (ctrl.rst_n != rst_n.read() || ctrl.boot_hold != boot_hold.read())', 'if (false)', 'kalam_ksb_test', 'control_mismatch'),
                ('lost-read-agreement', 'if (s.bus.read && observed != s.value)', 'if (false)', 'kalam_ksb_test', 'peek_mismatch'),
                ('lost-ut-release', 'if (ut_ && ctrl.rst_n && !ctrl.boot_hold) ut_->set_boot_hold(false);', '// release removed', 'kalam_ksb_rtl', 'gpio_ut'),
                ('lost-pure-peek', 'return reader_(r.address);', 'auto v = reader_(r.address); if (lt_) transport({r, v.rdata, cycle_}); return v;', 'kalam_ksb_rtl', 'counter_lt'),
            ]
            for name, old, new, binary, case in faults:
                if original.count(old) != 1: raise AssertionError('mutation anchor changed: ' + name)
                header.write_text(original.replace(old, new))
                build(mutant_build, binary)
                run([mutant_build / binary, case], code=1, marker='KSB_ASSERT')
                record('MUTANT_CAUGHT_' + name)
            header.write_text(original)
            build(mutant_build)
            run([CTEST, '--test-dir', mutant_build, '--output-on-failure'], marker='100% tests passed')
            record('RESTORED_KSB_SUITE_PASS')

            # Check the compiler cache and header isolation guards.
            helper = mutant / 'cmake/KalamVerilator.cmake'
            helper_original = helper.read_text()
            helper.write_text(helper_original.replace('set(OBJCACHE_ENABLED OFF)', '# cache guard removed'))
            wrapper_build = base / 'mutant-cache'
            # A stand-in ccache first on PATH, so the upstream package finds one on every machine.
            # Without it this mutant changes nothing on a host that has no ccache installed.
            stand_in = base / 'stand-in-ccache'
            stand_in.mkdir()
            (stand_in / 'ccache').write_text('#!/bin/sh\n[ "$1" = --version ] && { echo "ccache stand-in"; exit 0; }\nexec "$@"\n')
            (stand_in / 'ccache').chmod(0o755)
            with_ccache = dict(os.environ, PATH=f'{stand_in}{os.pathsep}{os.environ.get("PATH", "")}')
            run([CMAKE, '-S', mutant / 'tests/rtl', '-B', wrapper_build, '-DCMAKE_MAKE_PROGRAM=' + str(MAKE), '-DKALAM_PYTHON=' + str(PYTHON)],
                env=with_ccache)
            spec = importlib.util.spec_from_file_location('wrapper_checks', ROOT / 'tests/rtl/run_checks.py')
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            try: module.require_no_host_cache(wrapper_build)
            except AssertionError as e:
                if 'HOST_CACHE_REFUSED' not in str(e): raise
            else: raise AssertionError('host cache guard did not fail')
            record('MUTANT_CAUGHT_lost-host-cache-disable')
            helper.write_text(helper_original.replace('add_dependencies(${target} ${target}_headers)', '# header dependency removed'))
            foreign = base / 'foreign-header'
            shutil.copytree(SDK / 'include/sysc', foreign / 'sysc')
            wrapper_build = base / 'mutant-audit-dependency'
            run([CMAKE, '-S', mutant / 'tests/rtl', '-B', wrapper_build, '-DCMAKE_MAKE_PROGRAM=' + str(MAKE),
                 '-DKALAM_PYTHON=' + str(PYTHON), '-DCMAKE_CXX_FLAGS=-I' + str(foreign)])
            # The hardened runner requires this normal build to fail. The fault
            # lets it succeed, demonstrating the negative assertion's necessity.
            output = run([CMAKE, '--build', wrapper_build, '--target', 'kalam_rtl_test', '-j2'])
            try: module.require_foreign_header_refusal(0, output, wrapper_build / 'kalam_rtl_test')
            except AssertionError as e:
                if 'FOREIGN_HEADER_GUARD_MISSING' not in str(e): raise
            else: raise AssertionError('normal-build header refusal assertion did not fail')
            record('MUTANT_CAUGHT_lost-header-audit-dependency')
            helper.write_text(helper_original)
        for relative, before in sources.items():
            if sha(ROOT / relative) != before: raise AssertionError('source changed during proof: ' + relative)
        report['result'] = 'KSB_CHECKS_PASS'
        print(report['result'], flush=True)
        return 0
    except (AssertionError, OSError, subprocess.SubprocessError) as e:
        report['result'] = 'KSB_CHECKS_FAIL'
        report['error'] = str(e)
        print(e, file=sys.stderr)
        return 1
    finally:
        (base / 'evidence.json').write_text(json.dumps(report, indent=2) + '\n')
        print('evidence=' + str(base / 'evidence.json'), flush=True)


if __name__ == '__main__':
    raise SystemExit(main())
