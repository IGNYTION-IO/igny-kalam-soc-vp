#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : generate.py
# Created     : 2026-11-13
# Description : Generate the register artifacts from the register contract.
# =============================================================================
"""Generate the Kalam register artifacts from the register contract."""
import argparse
from pathlib import Path
import sys

from check_regmap import ContractError, load, require, validate
from configuration import resolve
from emit import render

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--regmap', type=Path, default=ROOT/'spec/regmap.yaml')
    parser.add_argument('--config', type=Path)
    parser.add_argument('--out', type=Path)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    try:
        raw = args.regmap.read_bytes()
        data = load(args.regmap)
        validate(data)
        identity = resolve(data, load(args.config) if args.config else None)
        out = (args.out or ROOT).resolve()
        if identity['variant']:
            require(args.out is not None and not out.is_relative_to(ROOT),
                    'variant output must use an explicit build directory outside the source tree')
        artifacts = render(data, identity, raw)
        # Check all destinations before the first write; never traverse a source-tree symlink.
        for relative in artifacts:
            require((out/relative).resolve().is_relative_to(out), 'output symlink escapes selected directory')
        stale = []
        for relative, content in artifacts.items():
            path = out/relative
            if args.check:
                if not path.is_file() or path.read_bytes() != content.encode('utf-8'):
                    stale.append(relative)
            else:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(content.encode('utf-8'))
        for relative in stale:
            print(f'STALE {relative}', file=sys.stderr)
        if stale:
            return 1
        print(f'{"CHECKED" if args.check else "GENERATED"} {identity["label"]}: {len(artifacts)} artifacts')
        return 0
    except (ContractError, OSError, KeyError, TypeError, ValueError) as error:
        print(f'GENERATION REFUSED: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
