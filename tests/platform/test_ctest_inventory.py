#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_ctest_inventory.py
# Created     : 2026-11-26
# Description : Tests for the proof runner's CTest inventory guard.
# =============================================================================
"""Exercise the proof runner's inventory guard using real CMake/CTest fixtures."""
from pathlib import Path
import tempfile
import unittest

import run_checks


class CTestInventoryTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='kalam-ctest-inventory-')
        self.addCleanup(self.temp.cleanup)
        self.source = Path(self.temp.name) / 'source'
        self.build = Path(self.temp.name) / 'build'
        self.source.mkdir()

    def configure(self, *, omit=None, hook_label='build-hooks', extra=False, disabled=None,
                  skipped=None, failed=None, substituted=None):
        lines = ['cmake_minimum_required(VERSION 3.24)', 'project(InventoryFixture NONE)',
                 'enable_testing()']
        self.expected_commands = {}
        for name in sorted(run_checks.EXPECTED_TESTS | ({'unexpected_selected'} if extra else set())):
            if name == omit:
                continue
            label = hook_label if name == 'platform_build_hooks' else 'wrapper'
            script = "print('KALAM_FIXTURE_SKIP')" if name == skipped else 'raise SystemExit(1)' if name == failed else 'pass'
            self.expected_commands[name] = [str(run_checks.PYTHON), '-c', script]
            command = f'"{run_checks.PYTHON}" -c "{script}"'
            if name == substituted:
                command = '"${CMAKE_COMMAND}" -E true'
            lines += [f'add_test(NAME {name} COMMAND {command})',
                      f'set_tests_properties({name} PROPERTIES LABELS {label})']
            if name == disabled:
                lines += [f'set_tests_properties({name} PROPERTIES DISABLED TRUE)']
            if name == skipped:
                lines += [f'set_tests_properties({name} PROPERTIES SKIP_REGULAR_EXPRESSION KALAM_FIXTURE_SKIP)']
        (self.source / 'CMakeLists.txt').write_text('\n'.join(lines) + '\n')
        run_checks.run([run_checks.CMAKE, '-S', self.source, '-B', self.build,
                        '-G', 'Unix Makefiles', f'-DCMAKE_MAKE_PROGRAM={run_checks.MAKE}'])

    def check_ctest(self, **kwargs):
        return run_checks.ctest_checks(self.build, expected_commands=self.expected_commands, **kwargs)

    def test_missing_hook_registration_is_refused(self):
        self.configure(omit='platform_build_hooks')
        # A prior successful receipt cannot supply execution evidence for this run.
        stale = self.build / 'wrapper-ctest.xml'
        stale.write_text('<testsuite/>\n')
        with self.assertRaisesRegex(AssertionError, 'CTEST_INVENTORY_REFUSED'):
            self.check_ctest()
        self.assertFalse(stale.exists())

    def test_renamed_hook_label_is_refused(self):
        self.configure(hook_label='other')
        with self.assertRaisesRegex(AssertionError, 'CTEST_INVENTORY_REFUSED'):
            self.check_ctest()

    def test_wrapper_only_label_selection_is_refused(self):
        self.configure()
        with self.assertRaisesRegex(AssertionError, 'CTEST_INVENTORY_REFUSED'):
            self.check_ctest(labels='wrapper')

    def test_missing_wrapper_case_is_refused(self):
        self.configure(omit='wrapper_reset')
        with self.assertRaisesRegex(AssertionError, 'CTEST_INVENTORY_REFUSED'):
            self.check_ctest()

    def test_unexpected_selected_test_is_refused(self):
        self.configure(extra=True)
        with self.assertRaisesRegex(AssertionError, 'CTEST_INVENTORY_REFUSED'):
            self.check_ctest()

    def test_empty_selection_is_refused(self):
        self.configure()
        with self.assertRaisesRegex(AssertionError, 'CTEST_INVENTORY_REFUSED'):
            self.check_ctest(labels='nothing-matches')

    def test_disabled_required_case_is_refused(self):
        self.configure(disabled='wrapper_reset')
        with self.assertRaisesRegex(AssertionError, 'CTEST_EXECUTION_REFUSED'):
            self.check_ctest()

    def test_skipped_required_case_is_refused(self):
        self.configure(skipped='wrapper_reset')
        with self.assertRaisesRegex(AssertionError, 'CTEST_EXECUTION_REFUSED'):
            self.check_ctest()

    def test_failed_required_case_is_refused(self):
        self.configure(failed='wrapper_reset')
        with self.assertRaises(AssertionError):
            self.check_ctest()

    def test_substituted_wrapper_command_is_refused(self):
        self.configure(substituted='wrapper_reset')
        with self.assertRaisesRegex(AssertionError, 'CTEST_COMMAND_REFUSED'):
            self.check_ctest()

    def test_substituted_hook_command_is_refused(self):
        self.configure(substituted='platform_build_hooks')
        with self.assertRaisesRegex(AssertionError, 'CTEST_COMMAND_REFUSED'):
            self.check_ctest()

    def test_exact_executed_set_is_recorded(self):
        self.configure()
        report = self.check_ctest()
        self.assertIsInstance(report, dict)
        self.assertEqual(report['expected_tests'], sorted(run_checks.EXPECTED_TESTS))
        self.assertEqual(report['executed_tests'], sorted(run_checks.EXPECTED_TESTS))
        self.assertEqual(report['labels'], 'wrapper|build-hooks')


if __name__ == '__main__':
    unittest.main(verbosity=2)
