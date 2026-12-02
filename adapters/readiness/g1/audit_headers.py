#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : audit_headers.py
# Created     : 2026-11-14
# Description : Audit actual compiler dependencies, including same-version host headers.
# =============================================================================
"""Audit actual compiler dependencies, including same-version host headers."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess


def audit(build,sdk):
    commands=json.loads((build/'compile_commands.json').read_text())
    entries=[e for e in commands if Path(e['file']).name=='main.cpp']
    if len(entries)!=1: raise ValueError('expected one G1 compile command')
    entry=entries[0]
    args=entry.get('arguments') or shlex.split(entry['command'])
    filtered=[]; skip=False
    for arg in args:
        if skip: skip=False; continue
        if arg in ('-o','-MF','-MT','-MQ'): skip=True; continue
        if arg in ('-c','-MD','-MMD','-MP'): continue
        filtered.append(arg)
    command=filtered+['-M','-MT','kalam_g1_dependency_audit','-o','-']
    result=subprocess.run(command,cwd=entry['directory'],capture_output=True,text=True,check=True)
    prefix,separator,dependencies=result.stdout.partition(':')
    if not separator or prefix.strip()!='kalam_g1_dependency_audit': raise ValueError('malformed compiler dependency output')
    paths=[Path(p).resolve() for p in shlex.split(dependencies.replace('\\\n',' '))]
    relevant=sorted(set(p for p in paths if p.name in ('systemc','cci_configuration','tlm') or
                        any(part in ('sysc','cci','tlm_core','tlm_utils') for part in p.parts)))
    critical=[sdk/'include'/p for p in ['systemc','sysc/kernel/sc_ver.h','cci_configuration','cci/core/cci_version.h']]
    foreign=[str(p) for p in relevant if not p.is_relative_to(sdk/'include')]
    missing=[str(p) for p in critical if p.resolve() not in relevant]
    report=dict(result='G1_HEADERS_REFUSED' if foreign or missing else 'G1_HEADERS_PINNED',
                compiler_command=command,foreign_headers=foreign,missing_headers=missing,
                header_sha256={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in relevant})
    (build/'header-audit.json').write_text(json.dumps(report,indent=2)+'\n')
    if foreign or missing: raise ValueError('G1_HEADER_REFUSED: compiler selected headers outside the pinned SDK')
    print(f'G1_HEADERS_PINNED {len(relevant)} SystemC/CCI headers')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir',required=True,type=Path)
    parser.add_argument('--sdk',required=True,type=Path)
    args=parser.parse_args()
    try: audit(args.build_dir.resolve(),args.sdk.resolve())
    except (OSError,ValueError,subprocess.CalledProcessError) as error:
        print(error)
        return 2
    return 0


if __name__=='__main__': raise SystemExit(main())
