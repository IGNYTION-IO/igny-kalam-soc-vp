#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : check_resets.py
# Created     : 2026-11-12
# Description : Check the reset-table transcription against the spec.
# =============================================================================
"""Check the reset-table transcription against an explicit SPEC test oracle."""

import argparse
import copy
from pathlib import Path
import sys
import unittest

from check_regmap import ContractError, load, require, validate


# Separate transcription of Spec v1.2.1 pp9-14 and CNT-04/GPIO-02; never generated.
SPEC_RESETS = {
    'gpio.OUT': 0, 'gpio.OE': 0, 'gpio.IN': 0,
    'counters.CYCLE_LO': 0, 'counters.CYCLE_HI': 0,
    'counters.INSTRET_LO': 0, 'counters.INSTRET_HI': 0,
    'spim.CTRL': 0, 'spim.CLKDIV': 3, 'spim.RXDATA': 0, 'spim.STATUS': 0,
    **{f'spis.MBOX{i}': 0 for i in range(16)},
    'spis.CFG': 0, 'spis.STATUS': 0,
    'i2cm.CTRL': 0, 'i2cm.PRESC': 62, 'i2cm.TXDATA': 0, 'i2cm.RXDATA': 0, 'i2cm.STATUS': 0,
    **{f'i2cs.REG{i}': 0 for i in range(8)},
    'i2cs.ADDR': 0x42, 'i2cs.STATUS': 0,
}
UNSPECIFIED = set()
INTERNAL_RESETS = {
    'gpio.input_sync_stage1': (8, 0), 'gpio.input_sync_stage2': (8, 0),
    'counters.cycle': (64, 0), 'counters.instret': (64, 0),
    'counters.cycle_hi_latch': (32, 0), 'counters.instret_hi_latch': (32, 0),
}
NO_STORAGE = {'gpio.OUT_SET', 'gpio.OUT_CLR', 'gpio.OUT_TGL', 'spim.TXDATA',
              'i2cm.CMD', 'simctl.PUTC', 'simctl.EXIT'}


def check(data):
    validate(data)
    actual = {f"{b['name']}.{r['name']}": r['reset'] for b in data['banks'] for r in b['registers']}
    require(set(actual) == set(SPEC_RESETS) | UNSPECIFIED | NO_STORAGE, 'reset register set differs')
    for name, value in SPEC_RESETS.items():
        require(actual[name] == dict(kind='specified', value=value), f'SPEC reset mismatch: {name}')
    for names, kind in ((UNSPECIFIED, 'unspecified'), (NO_STORAGE, 'not_storage')):
        for name in names:
            require(actual[name] == dict(kind=kind, value=None), f'unknown/action reset changed: {name}')
    internal = {s['name']: s for s in data['internal_state']}
    require(len(data['internal_state']) == len(INTERNAL_RESETS) and
            set(internal) == set(INTERNAL_RESETS), 'internal reset-state set differs')
    for name, (width, value) in INTERNAL_RESETS.items():
        require(internal[name]['width_bits'] == width and internal[name]['reset'] ==
                dict(kind='specified', value=value), f'internal reset mismatch: {name}')
    reset = data['behavior']['reset']
    require(reset['boot_hold_sync_reset'] == [1, 1] and
            all(type(v) is int for v in reset['boot_hold_sync_reset']),
            'RST-04 boot-hold stages must reset to one')
    require(reset['boot_hold_sync_reset_control'] == 'synchronized_rst_n',
            'RST-04 reset must use synchronized rst_n')
    print('Spec v1.2.1 RESET_MATCH: 44 specified, 0 unspecified, 7 non-storage; 6 internal reset states; RST-04 two boot-hold stages reset to one')


class Checks(unittest.TestCase):
    def test_reset_mutants(self):
        source = load(Path(__file__).with_name('regmap.yaml'))
        with self.subTest('baseline'):
            check(source)
        for bank, reg in [('gpio', 'IN'), ('counters', 'CYCLE_LO'), ('counters', 'CYCLE_HI'),
                          ('counters', 'INSTRET_HI'), ('spim', 'CLKDIV'), ('i2cm', 'PRESC')]:
            with self.subTest(register=f'{bank}.{reg}'):
                data = copy.deepcopy(source)
                target = next(r for b in data['banks'] if b['name'] == bank
                              for r in b['registers'] if r['name'] == reg)
                target['reset']['value'] += 1
                with self.assertRaises(ContractError):
                    check(data)
        for field, value in [('boot_hold_sync_reset', [0, 1]),
                             ('boot_hold_sync_reset', [1, 0]),
                             ('boot_hold_sync_reset', [True, 1]),
                             ('boot_hold_sync_reset_control', 'raw_rst_n')]:
            with self.subTest(reset_field=field, value=value):
                data = copy.deepcopy(source)
                data['behavior']['reset'][field] = value
                with self.assertRaises(ContractError):
                    check(data)
        for name in INTERNAL_RESETS:
            with self.subTest(state=name):
                data = copy.deepcopy(source)
                next(s for s in data['internal_state'] if s['name'] == name)['reset']['value'] = 1
                with self.assertRaises(ContractError):
                    check(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path', nargs='?', type=Path, default=Path(__file__).with_name('regmap.yaml'))
    parser.add_argument('--selftest', action='store_true')
    args = parser.parse_args()
    if args.selftest:
        result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(Checks))
        return 0 if result.wasSuccessful() else 1
    try:
        check(load(args.path))
    except (ContractError, OSError, KeyError, ValueError, TypeError) as error:
        print(f'RESET CHECK FAILED: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
