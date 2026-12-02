#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_simctl_inventory.py
# Created     : 2026-11-27
# Description : Tests for simulation control proof accounting.
# =============================================================================
"""Exercise simulation-control proof accounting with real CTest fixtures (no IP claim)."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest

import run_simctl_checks as proof


class InventoryTests(unittest.TestCase):
    def test_required_names_commands_and_execution(self):
        for fault in ('none', 'missing', 'extra', 'wrong_command', 'disabled', 'skipped', 'failed'):
            with self.subTest(fault=fault), tempfile.TemporaryDirectory(prefix='kalam-simctl-inventory-') as tmp:
                root = Path(tmp)
                build = root / 'build'
                cases = list(proof.CASES)
                if fault == 'missing': cases.remove('ut')
                if fault == 'extra': cases.append('extra')
                script = ['cmake_minimum_required(VERSION 3.24)', 'project(SimctlAccounting NONE)', 'enable_testing()']
                for case in cases:
                    command_case = 'other' if fault == 'wrong_command' and case == 'ut' else case
                    script += [f'add_test(NAME platform_simctl_{case} COMMAND "${{CMAKE_BINARY_DIR}}/kalam_simctl_integration_test" {command_case})',
                               f'set_tests_properties(platform_simctl_{case} PROPERTIES LABELS platform-simctl)']
                if fault == 'disabled': script.append('set_tests_properties(platform_simctl_ut PROPERTIES DISABLED TRUE)')
                if fault == 'skipped': script.append('set_tests_properties(platform_simctl_ut PROPERTIES SKIP_RETURN_CODE 77)')
                (root / 'CMakeLists.txt').write_text('\n'.join(script) + '\n')
                proof.common.run([proof.common.CMAKE, '-S', root, '-B', build, '-G', 'Unix Makefiles',
                                  f'-DCMAKE_MAKE_PROGRAM={proof.common.MAKE}'], quiet=True)
                binary = build / 'kalam_simctl_integration_test'
                exit_code = 77 if fault == 'skipped' else 1 if fault == 'failed' else 0
                binary.write_text(f'#!/bin/sh\nif [ "$1" = ut ]; then exit {exit_code}; fi\nexit 0\n')
                binary.chmod(0o700)
                junit = build / 'platform-simctl-ctest.xml'
                junit.write_text('stale successful record must be removed')
                if fault == 'none':
                    report = proof.ctest_checks(build)
                    self.assertEqual(len(report['executed_tests']), len(cases))
                    self.assertEqual(report['junit_sha256'], hashlib.sha256(junit.read_bytes()).hexdigest())
                else:
                    with self.assertRaises(AssertionError) as caught:
                        proof.ctest_checks(build)
                    marker = ('INVENTORY_REFUSED' if fault in ('missing', 'extra') else
                              'COMMAND_REFUSED' if fault == 'wrong_command' else
                              'EXECUTION_REFUSED' if fault in ('disabled', 'skipped') else 'exit 8')
                    self.assertIn(marker, str(caught.exception))


if __name__ == '__main__':
    unittest.main()
