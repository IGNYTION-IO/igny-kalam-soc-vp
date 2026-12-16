#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_checks.py
# Created     : 2026-11-13
# Description : Run source, generation, compiled-bank and SV-constant checks.
# =============================================================================
"""Run source, generation, compiled-bank and SV-constants checks; no IP claims."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive',required=True,type=Path)
    parser.add_argument('--spec-pdf', required=True, type=Path)
    parser.add_argument('--cxx',default='g++')
    parser.add_argument('--cc',default='gcc')
    parser.add_argument('--verilator',required=True)
    args = parser.parse_args()
    env = dict(os.environ, KALAM_TEST_CXX=args.cxx, KALAM_TEST_CC=args.cc)
    python = [sys.executable,'-B']
    commands = [python+['spec/check_regmap.py','--selftest'],
                python+['spec/check_resets.py','--selftest'],
                python+['spec/check_sources.py', '--archive', str(args.archive.resolve()),
                        '--spec-pdf', str(args.spec_pdf.resolve())],
                python+['spec/generate.py','--check'],
                python+['-m','unittest','discover','-s','spec/tests','-v'],
                [args.verilator,'--lint-only','-Wall','-Wno-UNUSEDPARAM','rtl/pkg/kalam_regmap_pkg.sv']]
    try:
        for cmd in commands:
            subprocess.run(cmd,cwd=ROOT,env=env,check=True)
        with tempfile.TemporaryDirectory(prefix='kalam-bank-') as tmp:
            exe = str(Path(tmp)/'bank')
            subprocess.run([args.cxx,'-std=c++17','-Wall','-Wextra','-Werror',
                            '-fsanitize=address,undefined','-fno-omit-frame-pointer',
                            '-Ispec/include','-Ispec/generated/include','spec/tests/bank.cpp','-o',exe],
                           cwd=ROOT,check=True,env=env)
            # LeakSanitizer cannot run under a ptracing sandbox. Address/UB checks remain enabled.
            subprocess.run([exe],env=dict(env,ASAN_OPTIONS='detect_leaks=0'),check=True)
    except (subprocess.CalledProcessError,OSError) as error:
        print(f'CHECKS FAILED: {error}',file=sys.stderr)
        return 1
    print('REGISTER_GENERATION_CHECKS_OK (no SystemC/CCI/IP timing or RTL-port claim)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
