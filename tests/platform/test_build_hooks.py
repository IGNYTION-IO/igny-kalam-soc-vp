#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : test_build_hooks.py
# Created     : 2026-11-26
# Description : Configure the root build with CMake-only child fixtures.
# =============================================================================
"""Configure the real root build with explicit CMake-only child fixtures."""
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
HOME = Path.home()
CMAKE = HOME / 'Crucible/tools/cmake/4.4.5/tool_bin/cmake'
MAKE = HOME / 'Crucible/tools/make/4.4.1/tool_bin/make'
PYTHON = HOME / 'Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3'
CHILDREN = ('models', 'rtl', 'adapters/verilator', 'adapters/ksb_pins', 'vp', 'fw',
            'tests/rtl', 'tests/vp', 'tests/fw', 'tests/debug')


class BuildHookTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='kalam-build-hooks-')
        self.addCleanup(self.temp.cleanup)
        self.source = Path(self.temp.name) / 'source'
        self.build = Path(self.temp.name) / 'build'
        # These are the real root's declared source files. No CPU/IP behavior is
        # replaced or executed: only the child fixtures' custom targets are built.
        for name in ('CMakeLists.txt', 'cmake/KalamSystemC.cmake', 'cpu/iss.cpp',
                     'tests/platform/main.cpp'):
            destination = self.source / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(ROOT / name, destination)

    def configure(self, *arguments, failure=None, variables=None):
        command = [str(CMAKE), '-S', str(self.source), '-B', str(self.build), '-G', 'Unix Makefiles',
                   f'-DCMAKE_MAKE_PROGRAM={MAKE}', '-DCMAKE_CXX_COMPILER=/usr/bin/g++',
                   f'-DKALAM_PYTHON={PYTHON}', *arguments]
        # The caller's shell must not choose the build type or the flags.
        environment = {key: value for key, value in os.environ.items()
                       if key not in ('CMAKE_BUILD_TYPE', 'CXXFLAGS')}
        result = subprocess.run(command, text=True, capture_output=True, timeout=30,
                                env={**environment, **(variables or {})})
        output = result.stdout + result.stderr
        if failure:
            self.assertNotEqual(result.returncode, 0, output)
            self.assertIn(failure, output)
        else:
            self.assertEqual(result.returncode, 0, output)

    def visits(self):
        path = self.build / 'hook-visits.txt'
        return path.read_text().splitlines() if path.exists() else []

    def child(self, name, *, module=False, broken=False):
        directory = self.source / name
        directory.mkdir(parents=True, exist_ok=True)
        target = 'hook_' + name.replace('/', '_')
        if broken:
            content = 'message(FATAL_ERROR "KALAM_HOOK_BROKEN_CHILD")\n'
        else:
            content = '''if(NOT TARGET kalam_platform OR NOT TARGET SystemC::cci)
  message(FATAL_ERROR "KALAM_HOOK_PARENT_TARGET_MISSING")
endif()
'''
            if module:
                content += '''if(NOT KALAM_HOOK_MODULE_INCLUDED)
  message(FATAL_ERROR "KALAM_HOOK_MODULE_MUST_PRECEDE_CHILD")
endif()
'''
            content += f'''file(APPEND "${{CMAKE_BINARY_DIR}}/hook-visits.txt" "{name}\\n")
add_custom_target({target}
  COMMAND "${{CMAKE_COMMAND}}" -E touch "${{CMAKE_BINARY_DIR}}/{target}.built"
  VERBATIM)
'''
        (directory / 'CMakeLists.txt').write_text(content)
        return target

    def module(self, *, broken=False):
        path = self.source / 'cmake/KalamVerilator.cmake'
        path.write_text('message(FATAL_ERROR "KALAM_HOOK_BROKEN_MODULE")\n' if broken else '''
if(NOT TARGET SystemC::cci)
  message(FATAL_ERROR "KALAM_HOOK_SDK_MUST_PRECEDE_MODULE")
endif()
set(KALAM_HOOK_MODULE_INCLUDED TRUE)
file(APPEND "${CMAKE_BINARY_DIR}/hook-visits.txt" "module\\n")
''')

    def build_targets(self, targets):
        result = subprocess.run([str(CMAKE), '--build', str(self.build), '--target', *targets],
                                text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        for target in targets:
            self.assertTrue((self.build / (target + '.built')).is_file(), target)

    def test_all_children_and_optional_module_are_consumed_once(self):
        self.module()
        targets = [self.child(name, module=True) for name in CHILDREN]
        self.configure()
        self.assertCountEqual(self.visits(), ['module', *CHILDREN])
        self.build_targets(targets)

    def test_each_child_works_without_the_other_optional_paths(self):
        for name in CHILDREN:
            with self.subTest(child=name):
                target = self.child(name)
                self.configure()
                self.assertEqual(self.visits(), [name])
                self.build_targets([target])
                shutil.rmtree(self.source / name)
                shutil.rmtree(self.build)

    def test_all_optional_paths_may_be_absent(self):
        self.configure()
        self.assertEqual(self.visits(), [])

    def test_directories_without_cmake_are_skipped(self):
        for name in CHILDREN:
            (self.source / name).mkdir(parents=True, exist_ok=True)
        self.configure()
        self.assertEqual(self.visits(), [])

    def test_module_may_exist_without_children(self):
        self.module()
        self.configure()
        self.assertEqual(self.visits(), ['module'])

    def test_present_broken_child_is_not_silently_skipped(self):
        self.child('models', broken=True)
        self.configure(failure='KALAM_HOOK_BROKEN_CHILD')

    def test_present_broken_module_is_not_silently_skipped(self):
        self.module(broken=True)
        self.configure(failure='KALAM_HOOK_BROKEN_MODULE')

    def compile_flags(self):
        """The arguments of every compiler command that this build would run."""
        commands = json.loads((self.build / 'compile_commands.json').read_text())
        self.assertTrue(commands)
        return [shlex.split(entry['command']) for entry in commands]

    def optimisation(self):
        """The level in effect, the same for every file: the last -O that the compiler sees."""
        levels = {([None] + [f for f in flags if f.startswith('-O')])[-1]
                  for flags in self.compile_flags()}
        self.assertEqual(len(levels), 1, levels)
        return levels.pop()

    def assert_default_build(self):
        self.assertEqual(self.optimisation(), '-O1')
        for flags in self.compile_flags():
            self.assertNotIn('-DNDEBUG', flags)

    def test_without_a_build_type_the_build_is_optimised_and_keeps_assertions(self):
        self.configure()
        self.assert_default_build()

    def test_a_build_folder_with_an_empty_build_type_is_optimised_at_the_next_configure(self):
        root = self.source / 'CMakeLists.txt'
        current = root.read_text()
        # A root as it was before the default existed: everything between project() and the SDK check goes.
        start, end = current.index('project(KalamSoC'), current.index('include(cmake/KalamSystemC.cmake)')
        root.write_text(current[:start] + 'project(KalamSoC LANGUAGES CXX)\n' + current[end:])
        self.configure()
        self.assertIsNone(self.optimisation())
        self.assertIn('CMAKE_BUILD_TYPE:STRING=\n', (self.build / 'CMakeCache.txt').read_text())
        root.write_text(current)
        self.configure()
        self.assert_default_build()
        self.configure()
        self.assertEqual([flags.count('-O1') for flags in self.compile_flags()],
                         [1] * len(self.compile_flags()))

    def test_a_build_type_that_the_user_gives_wins(self):
        self.configure('-DCMAKE_BUILD_TYPE=Debug')
        self.assertIsNone(self.optimisation())
        for flags in self.compile_flags():
            self.assertIn('-g', flags)
        # It stays in the folder's cache, so a later plain configure keeps it.
        self.configure()
        self.assertIsNone(self.optimisation())
        self.configure('-DCMAKE_BUILD_TYPE=Release')
        self.assertEqual(self.optimisation(), '-O3')

    def test_a_build_type_from_the_environment_wins(self):
        self.configure(variables={'CMAKE_BUILD_TYPE': 'Debug'})
        self.assertIsNone(self.optimisation())

    def test_the_users_own_flags_win(self):
        self.configure('-DCMAKE_CXX_FLAGS=-O0')
        self.assertEqual(self.optimisation(), '-O0')


if __name__ == '__main__':
    unittest.main(verbosity=2)
