#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_contract.py
# Created     : 2026-11-13
# Description : Source-derived guard cases, independent of emitted files.
# =============================================================================
"""Source-derived guard cases, independent of emitted files."""
import copy
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_regmap import ContractError, load, validate


class ContractTests(unittest.TestCase):
    def test_clarified_fields_and_behavior_cannot_drift(self):
        source = load(Path(__file__).resolve().parents[1] / 'regmap.yaml')
        changes = [
            lambda d: d['banks'][2]['registers'][1]['fields'][0].update(width=7),
            lambda d: d['banks'][4]['registers'][1]['fields'][0].update(width=11),
            lambda d: d['banks'][5]['registers'][0]['fields'][0].update(width=32),
            lambda d: d['banks'][3]['registers'][16]['fields'][0].update(lsb=1),
            lambda d: d['banks'][2]['registers'][3].update(access='rw'),
            lambda d: d['banks'][3]['registers'][17]['fields'][0].update(access='rw'),
            lambda d: d['behavior']['spim'].update(completion='idle_cpol_zero'),
            lambda d: d['behavior']['core']['halting_clock'].update(instret_increment=1),
            lambda d: d['behavior']['i2cm']['legal_cmd_values'].append(16),
            lambda d: d['behavior']['spim'].update(duration_clocks='8*(CLKDIV+1)'),
            lambda d: d['behavior']['reset'].update(execute_after_synchronized_boot_hold_fall_cycles=2),
            lambda d: d.update(archive_sha256='0' * 64),
            lambda d: d['banks'][0]['registers'][2]['fields'][0].update(value_source='stored'),
            lambda d: d['behavior']['counters'].update(boot_hold_preserves_high_latches=False),
            lambda d: d['sources'][1].update(sha256='8aee1e9729e116a48b1c7c2a482f3d1f62893841d8c20bb669d439a6b8122cf3'),
            lambda d: d['banks'][1]['registers'][0].update(read_effect_id='none'),
            lambda d: d['banks'][3]['registers'][5]['array_binding'].update(index=4),
            lambda d: d['generation']['default_instances'][2].update(slot=6),
        ]
        for i, change in enumerate(changes):
            with self.subTest(mutation=i):
                data = copy.deepcopy(source)
                change(data)
                with self.assertRaises(ContractError):
                    validate(data)


if __name__ == '__main__':
    unittest.main()
