#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : audit_headers.py
# Created     : 2026-11-27
# Description : Audit a generated wrapper's real compiler dependencies.
# =============================================================================
"""Audit the wrapper's real compiler dependencies without shared projection files."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--verilator-root', type=Path, required=True)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    commands = json.loads((args.build_dir / 'compile_commands.json').read_text())
    entries = [e for e in commands if Path(e['file']).resolve() == args.source.resolve()]
    if len(entries) != 1:
        raise ValueError('expected one actual wrapper compile command')
    entry = entries[0]
    command = []
    skip = False
    for arg in entry.get('arguments') or shlex.split(entry['command']):
        if skip:
            skip = False
            continue
        if arg in ('-o', '-MF', '-MT', '-MQ'):
            skip = True
        elif arg not in ('-c', '-MD', '-MMD', '-MP'):
            command.append(arg)
    command += ['-M', '-MT', 'kalam_rtl_headers', '-o', '-']
    result = subprocess.run(command, cwd=entry['directory'], capture_output=True, text=True, check=True)
    target, separator, dependencies = result.stdout.partition(':')
    if not separator or target.strip() != 'kalam_rtl_headers':
        raise ValueError('malformed compiler dependency output')
    paths = {Path(p).resolve() for p in shlex.split(dependencies.replace('\\\n', ' '))}
    sdk_include = args.sdk.resolve() / 'include'
    rtl_include = args.verilator_root.resolve() / 'include'
    sdk_paths = {p for p in paths if p.name in ('systemc', 'systemc.h', 'cci_configuration', 'tlm')
                 or any(part in ('sysc', 'cci', 'tlm_core', 'tlm_utils') for part in p.parts)}
    rtl_paths = {p for p in paths if p.name.startswith('verilated')}
    foreign = sorted(str(p) for p in sdk_paths if not p.is_relative_to(sdk_include))
    foreign += sorted(str(p) for p in rtl_paths if not p.is_relative_to(rtl_include))
    critical = [sdk_include / p for p in ('systemc', 'sysc/kernel/sc_ver.h', 'cci_configuration', 'cci/core/cci_version.h')]
    # A wrapper may have no compiled view; that case must still elaborate-refuse.
    if rtl_paths:
        critical += [rtl_include / 'verilated.h', rtl_include / 'verilated_sc.h']
    missing = sorted(str(p) for p in critical if p.resolve() not in paths)
    report = dict(command=command, foreign=foreign, missing=missing,
                  header_sha256={str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(sdk_paths | rtl_paths)})
    (args.output or args.source.parent / 'header-audit.json').write_text(json.dumps(report, indent=2) + '\n')
    if foreign or missing:
        raise ValueError(f'KALAM_RTL_HEADERS_REFUSED: foreign={foreign}, missing={missing}')
    print('KALAM_RTL_HEADERS_PINNED')


if __name__ == '__main__':
    main()
