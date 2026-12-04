#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : expect.py
# Created     : 2026-11-27
# Description : Check a test's outcome and its diagnostic.
# =============================================================================
"""Check both outcome and diagnostic, including the zero-time refusal boundary."""
import argparse
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', required=True)
    parser.add_argument('--case', required=True)
    args = parser.parse_args()
    expected = {
        'default': (0, 'RTL_WRAPPER_PASS left=model right=model'),
        'student': (0, 'RTL_WRAPPER_PASS left=student right=student'),
        'mixed': (0, 'RTL_WRAPPER_PASS left=model right=student'),
        'reversed': (0, 'RTL_WRAPPER_PASS left=model right=student'),
        'unknown': (2, 'UNKNOWN_RTL_VIEW: soc.left.view = rtl'),
        'typo': (2, 'UNKNOWN_RTL_PARAMETER: soc.left.veiw'),
        'model_only': (2, 'UNKNOWN_RTL_PARAMETER: soc.left.quantum_cycles'),
        'late_view': (2, '/Accellera/CCI/SET_PARAM_FAILED: Parameter locked.'),
        'wrong_expected': (1, 'WRAPPER_MISMATCH closing_edge cycle=11'),
        'missing_student': (2, 'MISSING_RTL_SOURCE: soc.left.view = student'),
        'missing_model': (2, 'MISSING_RTL_SOURCE: soc.left.view = model'),
    }
    code, marker = expected[args.case]
    mode = {'missing_student': 'student', 'missing_model': 'default'}.get(args.case, args.case)
    result = subprocess.run([args.binary, mode], capture_output=True, text=True, timeout=15)
    output = result.stdout + result.stderr
    print(output, end='')
    if result.returncode != code or marker not in output:
        raise AssertionError(f'{args.case}: expected exit={code}, marker={marker!r}; got {result.returncode}')
    if code == 2 and 'time=0 s' not in output:
        raise AssertionError(f'{args.case}: refusal must precede simulation')
    if code == 0 and 'edges=320 resets=6' not in output:
        raise AssertionError('incomplete clock/reset coverage')


if __name__ == '__main__':
    main()
