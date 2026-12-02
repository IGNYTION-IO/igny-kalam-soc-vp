#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : check_sources.py
# Created     : 2026-11-12
# Description : Compare the register contract to the supplied spec archive.
# =============================================================================
"""Compare the register contract to a local specification archive; copy no source files."""

import argparse
import hashlib
from pathlib import Path
import sys
import zipfile

from check_regmap import ContractError, load, require, validate


def check(data, archive_path):
    validate(data)
    require(hashlib.sha256(Path(archive_path).read_bytes()).hexdigest() == data['archive_sha256'],
            'archive hash mismatch: expected the governing Spec v1.2 archive')
    with zipfile.ZipFile(archive_path) as archive:
        for source in data['sources']:
            actual = hashlib.sha256(archive.read(source['filename'])).hexdigest()
            require(actual == source['sha256'], f"source hash mismatch: {source['id']}")
    print(f'Spec v1.2 SOURCE_IDENTITY_MATCH: {len(data["sources"])} archive members')
    print('Source identity only; executable behavior requires model tests.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', required=True, type=Path)
    parser.add_argument('--regmap', type=Path, default=Path(__file__).with_name('regmap.yaml'))
    args = parser.parse_args()
    try:
        check(load(args.regmap), args.archive)
    except (ContractError, OSError, KeyError, ValueError, zipfile.BadZipFile) as error:
        print(f'SOURCE CHECK FAILED: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
