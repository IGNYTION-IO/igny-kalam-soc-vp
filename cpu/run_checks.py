#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run_checks.py
# Created     : 2026-11-13
# Description : Check the ISA core; the independent-reference gate stays separate.
# =============================================================================
"""Check the ISA core; optional independent-reference gate remains distinct."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parents[1]


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx',default='g++')
    parser.add_argument('--riscv-tools',type=Path,help='also require independent GNU simulator qualification and differential tests')
    args=parser.parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix='kalam-cpu-check-') as tmp:
            root=Path(tmp)
            common=[args.cxx,'-std=c++17','-Wall','-Wextra','-Werror','-Icpu/include','-Ifw','cpu/iss.cpp']
            subprocess.run(common+['-fsanitize=address,undefined','-fno-omit-frame-pointer',
                'tests/cpu/semantics.cpp','-o',str(root/'semantics')],cwd=ROOT,check=True)
            subprocess.run([str(root/'semantics')],env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'),check=True)
            subprocess.run([sys.executable,'-B','tests/cpu/mutations.py','--cxx',args.cxx],cwd=ROOT,check=True)
            subprocess.run(common+['tests/cpu/trace.cpp','-o',str(root/'trace')],cwd=ROOT,check=True)
            print('CPU_LOCAL_CHECKS_OK (ISA engine only; no SystemC/IP/platform/ELF acceptance)',flush=True)
            if args.riscv_tools:
                command=[sys.executable,'-B','tests/cpu/reference.py','--riscv-tools',str(args.riscv_tools.resolve()),
                         '--iss-trace',str(root/'trace'),'--seeds','50']
                result=subprocess.run(command,cwd=ROOT)
                return result.returncode
            print('INDEPENDENT_REFERENCE_NOT_RUN (requires --riscv-tools)',flush=True)
    except (subprocess.CalledProcessError,OSError) as error:
        print(f'CPU_CHECKS_FAILED: {error}',file=sys.stderr)
        return 1
    return 0


if __name__=='__main__': raise SystemExit(main())
