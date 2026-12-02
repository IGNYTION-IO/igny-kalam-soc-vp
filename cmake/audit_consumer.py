#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : audit_consumer.py
# Created     : 2026-11-14
# Description : Apply the SDK dependency audit to one consumer's compile command.
# =============================================================================
"""Apply the delivered SDK dependency auditor to one actual consumer command."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build-dir', type=Path, required=True)
    p.add_argument('--sdk', type=Path, required=True)
    p.add_argument('--source', type=Path, required=True)
    args = p.parse_args()
    root = Path(__file__).resolve().parents[1]
    spec = importlib.util.spec_from_file_location('kalam_g1_audit', root / 'adapters/readiness/g1/audit_headers.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    commands = json.loads((args.build_dir / 'compile_commands.json').read_text())
    source = args.source.resolve()
    chosen = [e for e in commands if Path(e['file']).resolve() == source]
    if len(chosen) != 1:
        raise ValueError('expected exactly one actual consumer compile command')
    # All native audit targets can run concurrently. Keep each consumer's
    # command projection and report in its own stable source namespace.
    key = hashlib.sha256(str(source).encode('utf-8')).hexdigest()
    projection = args.build_dir / 'consumer-header-audits' / key
    projection.mkdir(parents=True, exist_ok=True)
    # Preserve the real filename, working directory and compiler arguments unchanged.
    (projection / 'compile_commands.json').write_text(json.dumps(chosen))
    module.audit(projection.resolve(), args.sdk.resolve())


if __name__ == '__main__':
    main()
