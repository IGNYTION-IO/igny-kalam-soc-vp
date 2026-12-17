#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : check_host_paths.py
# Created     : 2026-12-08
# Description : Refuses absolute host paths in scripts and build files unless listed with a reason.
# =============================================================================
"""Refuse absolute host paths (/usr, /opt, /etc, /lib, /bin, ...) in the project's scripts and
build files, unless the path is listed below with the reason it is safe.

A check that runs a program from the host, or reads a host package's files, passes on a machine
that has that package and fails on a fresh one. The guide asks only for a host C/C++ compiler and
git; everything else comes from the igny-installed tools under ~/Crucible. A negative control that
needs a "second" copy of a tool makes that copy itself, from the pinned one, in its scratch folder.

Two kinds of entry:
- ANYWHERE: the host path is a stated prerequisite or part of every glibc system.
- IN_FILE: the path appears only in that file, which hands it to a guard that refuses it by
  comparing paths; the check must pass whether or not the path exists on the host. A new use of
  the same path in any other file is refused until it is reviewed and listed.
An IN_FILE entry that no longer occurs is refused too, so the list stays exact.

What is scanned: the files git tracks (or has staged) that end in one of SCANNED_SUFFIXES, are named in
SCANNED_NAMES, or start with '#!'. Local files that git does not know are not scanned, so the result
depends only on the sources. A source archive has no git record; there every such file is scanned.
Documents (.md), RTL and C++ are not scanned. A whole-line comment may name a host path to explain a
trap, but a '#!' first line selects a program, so it must be one of INTERPRETERS.

Usage: check_host_paths.py [--root DIR]     prints HOST_PATHS_PASS <uses>, or the refusals
       check_host_paths.py --self-test      proves the check refuses what it must
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

ANYWHERE = {
    '/usr/bin/g++': 'the host C++ compiler the guide requires (build-essential)',
    '/usr/bin/ldd': 'part of the C library package, present on every glibc system',
}
IN_FILE = {
    ('adapters/readiness/g1/run.py', '/usr/bin/cmake'): 'refused by path before it is run',
    ('adapters/readiness/g1/run.py', '/usr'): 'a SystemC prefix refused by path',
    ('tests/rtl/run_checks.py', '/usr/bin/make'): 'refused by path at configure time',
    ('tests/rtl/run_checks.py', '/usr'): 'a SystemC prefix refused by path',
    ('tests/rtl/run_checks.py', '/usr/bin/python3'): 'refused by path at configure time',
    ('tests/rtl/test_generator.py', '/usr/bin/verilator'): 'refused by path before it is run',
    ('tests/debug/audit.py', '/usr/include'): "the compiler's own system headers, accepted by the audit",
    ('tests/debug/audit.py', '/usr/lib/gcc'): "the compiler's own system headers, accepted by the audit",
    ('tests/debug/audit.py', '/usr/lib/linux/uapi'): "the compiler's own system headers, accepted by the audit",
}

# Every '#!' line allowed as the first line of a script.
INTERPRETERS = {'#!/usr/bin/env python3'}

SCANNED_SUFFIXES = {'.py', '.cmake', '.sh', '.mk', '.in', '.json', '.yaml', '.yml', '.S', '.ld'}
SCANNED_NAMES = {'CMakeLists.txt', 'Makefile'}
SKIPPED_DIRS = {'.git', '__pycache__'}
SELF = 'tests/host/check_host_paths.py'  # its tables and examples name host paths on purpose
# An absolute path to a host system directory, at the start of a token: after a quote, '=', '('
# or whitespace. A '#!' line is checked against INTERPRETERS instead.
HOST_PATH = re.compile(r"""(?:(?<=['"=(\s])|^)(/(?:usr|opt|etc|lib|lib32|lib64|bin|sbin|snap)(?:/[\w.+@-]+)*)""")


def git(root, *arguments):
    """Run git on `root`; a GIT_DIR left in the environment must not point it at another repository."""
    environment = {name: value for name, value in os.environ.items() if not name.startswith('GIT_')}
    return subprocess.run(['git', '-C', str(root), *arguments], env=environment, check=True,
                          capture_output=True, text=True).stdout


def source_files(root):
    """The files git tracks under `root`, or every file where there is no git record."""
    if (root / '.git').exists():
        return [root / name for name in git(root, 'ls-files', '-z').split('\0') if name]
    return [path for path in root.rglob('*')
            if not any(part in SKIPPED_DIRS for part in path.relative_to(root).parts)]


def scanned_files(root):
    for path in sorted(source_files(root)):
        if not path.is_file():
            continue
        if path.suffix in SCANNED_SUFFIXES or path.name in SCANNED_NAMES:
            yield path
        else:
            with path.open('rb') as file:
                if file.read(2) == b'#!':
                    yield path


def scan(root, anywhere=ANYWHERE, in_file=IN_FILE):
    """Return (uses, refusals). A refusal is a line of text naming the file, line and path."""
    uses, refusals, seen = 0, [], set()
    for path in scanned_files(root):
        relative = path.relative_to(root).as_posix()
        if relative == SELF:
            continue
        for number, line in enumerate(path.read_text(errors='replace').splitlines(), 1):
            if number == 1 and line.startswith('#!'):
                uses += 1
                if line.rstrip() not in INTERPRETERS:
                    refusals.append(f'{relative}:1: {line.rstrip()}: not a declared interpreter')
                continue
            if line.lstrip().startswith('#'):
                continue  # a whole-line comment may name a host path to explain a trap
            for match in HOST_PATH.finditer(line):
                host_path = match.group(1)
                uses += 1
                if host_path in anywhere:
                    continue
                if (relative, host_path) in in_file:
                    seen.add((relative, host_path))
                    continue
                refusals.append(f'{relative}:{number}: {host_path}: not a declared prerequisite; '
                                'make the copy the check needs from the pinned tool, or list it with a reason')
    for relative, host_path in sorted(set(in_file) - seen):
        refusals.append(f'{relative}: {host_path}: listed but no longer used; remove the entry')
    return uses, refusals


class SelfTest(unittest.TestCase):
    def tree(self, files):
        self.temp = tempfile.TemporaryDirectory(prefix='kalam-host-paths-')
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        for name, text in files.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text)
        return root

    def test_host_tool_run_is_refused(self):
        root = self.tree({'tests/a.py': "run(['/usr/bin/cmake', '-S', src])\n"})
        uses, refusals = scan(root, in_file={})
        self.assertEqual(uses, 1)
        self.assertEqual(len(refusals), 1)
        self.assertIn('tests/a.py:1: /usr/bin/cmake', refusals[0])

    def test_host_package_files_are_refused(self):
        root = self.tree({'tests/b.py': "Path('/usr/include/systemc')\n",
                          'CMakeLists.txt': 'set(P /usr/lib/x86_64-linux-gnu/libsystemc.so)\n',
                          'tests/c.py': "f'-DKALAM_SYSTEMC_PREFIX=/usr'\n"})
        _, refusals = scan(root, in_file={})
        self.assertEqual(len(refusals), 3)

    def test_in_file_entry_does_not_cover_other_files(self):
        root = self.tree({'tests/a.py': "x = '/usr/bin/cmake'\n", 'tests/b.py': "y = '/usr/bin/cmake'\n"})
        _, refusals = scan(root, in_file={('tests/a.py', '/usr/bin/cmake'): 'refused by path'})
        self.assertEqual(len(refusals), 1)
        self.assertIn('tests/b.py:1: /usr/bin/cmake', refusals[0])

    def test_stale_entry_is_refused(self):
        root = self.tree({'tests/a.py': 'pass\n'})
        _, refusals = scan(root, in_file={('tests/a.py', '/usr/bin/cmake'): 'refused by path'})
        self.assertEqual(len(refusals), 1)
        self.assertIn('no longer used', refusals[0])

    def test_whole_line_comment_is_ignored(self):
        root = self.tree({'CMakeLists.txt': '# a distribution SystemC in /usr would win here\n',
                          'tests/a.py': "    # never run /usr/bin/cmake\nrun(['/usr/bin/cmake'])  # trailing\n"})
        uses, refusals = scan(root, in_file={})
        self.assertEqual(uses, 1)
        self.assertIn('tests/a.py:2: /usr/bin/cmake', refusals[0])

    def test_allowed_and_unmatched_text_passes(self):
        root = self.tree({'tests/a.py': "#!/usr/bin/env python3\nrun(['/usr/bin/g++', 'x/usr/lib', 'vp/bin/y'])\n",
                          'docs/notes.md': "'/usr/bin/cmake'\n"})
        uses, refusals = scan(root, in_file={})
        self.assertEqual((uses, refusals), (2, []))

    def test_undeclared_interpreter_is_refused(self):
        root = self.tree({'tools/a.cmake': '#!/usr/bin/cmake -P\nmessage(x)\n',
                          'tools/b': '#!/usr/bin/env cmake -P\n',
                          'tools/c.py': '#!/usr/bin/env python3\n',
                          'tools/d.txt': 'not a script: /usr/bin/cmake\n'})
        uses, refusals = scan(root, in_file={})
        self.assertEqual(uses, 3)
        self.assertEqual([r.split(': ')[0] for r in refusals], ['tools/a.cmake:1', 'tools/b:1'])

    def test_only_tracked_files_are_scanned(self):
        culprit = "run(['/usr/bin/cmake'])\n"
        root = self.tree({'tests/tracked.py': 'pass\n', 'tests/local.py': culprit})
        git(root, 'init', '-q')
        git(root, 'add', 'tests/tracked.py')
        self.assertEqual(scan(root, in_file={}), (0, []))
        git(root, 'add', 'tests/local.py')
        _, refusals = scan(root, in_file={})
        self.assertEqual(len(refusals), 1)
        self.assertIn('tests/local.py:1: /usr/bin/cmake', refusals[0])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--root', type=Path, default=ROOT, help='tree to scan (default: this project)')
    mode.add_argument('--self-test', action='store_true', help='prove the check refuses what it must')
    args = parser.parse_args()
    if args.self_test:
        result = unittest.TextTestRunner(verbosity=1).run(unittest.defaultTestLoader.loadTestsFromTestCase(SelfTest))
        print('HOST_PATHS_SELF_TEST_PASS' if result.wasSuccessful() else 'HOST_PATHS_SELF_TEST_FAILED', flush=True)
        return 0 if result.wasSuccessful() else 1
    uses, refusals = scan(args.root.resolve())
    for refusal in refusals:
        print('HOST_PATH_REFUSED', refusal)
    if refusals:
        return 1
    print('HOST_PATHS_PASS', uses, flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
