#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : check_sources.py
# Created     : 2026-11-12
# Description : Verify the governing specification and companion archive.
# =============================================================================
"""Verify local specification and companion document identities without extracting them."""

import argparse
import hashlib
from pathlib import Path
import sys
import zipfile

from check_regmap import ContractError, load, require, validate


def check(data, archive_path, spec_pdf):
    validate(data)
    spec = next(source for source in data['sources'] if source['id'] == 'SPEC')
    require(hashlib.sha256(spec_pdf.read_bytes()).hexdigest() == spec['sha256'],
            'source hash mismatch: expected the standalone Spec v1.2.1 PDF')
    require(hashlib.sha256(Path(archive_path).read_bytes()).hexdigest() == data['archive_sha256'],
            'archive hash mismatch: expected the Spec v1.2 companion archive')
    with zipfile.ZipFile(archive_path) as archive:
        for source in data['sources']:
            if source['id'] == 'SPEC':
                continue
            actual = hashlib.sha256(archive.read(source['filename'])).hexdigest()
            require(actual == source['sha256'], f"source hash mismatch: {source['id']}")
    print('Spec v1.2.1 SOURCE_IDENTITY_MATCH: standalone Spec, archived SWIG and Arch-VP')
    print('Source identity only; executable behavior requires model tests.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', required=True, type=Path)
    parser.add_argument('--spec-pdf', required=True, type=Path)
    parser.add_argument('--regmap', type=Path, default=Path(__file__).with_name('regmap.yaml'))
    args = parser.parse_args()
    try:
        check(load(args.regmap), args.archive, args.spec_pdf)
    except (ContractError, OSError, KeyError, ValueError, zipfile.BadZipFile) as error:
        print(f'SOURCE CHECK FAILED: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
