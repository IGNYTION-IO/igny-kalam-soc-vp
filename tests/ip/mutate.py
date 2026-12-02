# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutate.py
# Created     : 2026-11-14
# Description : Shared mutation proof driver for the IP blocks.
# =============================================================================
"""Mutation proof driver for the IP blocks (Kalam IP contract 3).

Each block keeps its own table of mutants, a dict of name -> [(file, old, new)], and calls main().
A mutant re-creates a named defect in a scratch copy of the sources, rebuilds, and runs the whole
IP test suite. It is killed only if it builds and at least one test fails, or, when its name ends
in "[build]", if the build refuses it. A mutant that does not build otherwise proves nothing and
is reported as such. The source tree is never modified; `old` must occur exactly once.
"""
import argparse
import pathlib
import re
import shutil
import subprocess
import sys

FAILED_LINE = re.compile(r"^\s*\d+ - (\S+) \((.+)\)\s*$")


def run(cmd, cwd=None, timeout=900):
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       timeout=timeout)
    return p.returncode, p.stdout


def main(mutants):
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True)
    ap.add_argument("--scratch", required=True)
    ap.add_argument("--cmake", required=True)
    ap.add_argument("--make", required=True)
    ap.add_argument("--cxx", required=True)
    ap.add_argument("--only")
    a = ap.parse_args()
    root = pathlib.Path(a.root).resolve()
    scratch = pathlib.Path(a.scratch).resolve()
    if scratch.exists() and any(scratch.iterdir()):
        sys.exit("scratch directory must be empty")
    src, build = scratch / "src", scratch / "build"
    for part in ("ip", "tests/ip", "spec", "cmake", "devices", "tests/devices"):
        if (root / part).is_dir():
            shutil.copytree(root / part, src / part)
    ctest = str(pathlib.Path(a.cmake).with_name("ctest"))
    rc, out = run([a.cmake, "-S", str(src / "tests/ip"), "-B", str(build),
                   f"-DCMAKE_MAKE_PROGRAM={a.make}", f"-DCMAKE_CXX_COMPILER={a.cxx}",
                   f"-DKALAM_PYTHON={sys.executable}"])
    if rc:
        print(out)
        sys.exit("configure failed")

    def build_and_test():
        rc, out = run([a.cmake, "--build", str(build), "-j8"])
        if rc:
            return "no-build", out
        rc, out = run([ctest, "--output-on-failure"], cwd=build)
        return ("pass" if rc == 0 else "fail"), out

    state, out = build_and_test()
    if state != "pass":
        print(out)
        sys.exit("baseline does not pass; mutants prove nothing")
    print("baseline: all tests pass")

    killed = survived = broken = 0
    for name, edits in mutants.items():
        if a.only and a.only not in name:
            continue
        originals = {}
        try:
            for f, old, new in edits:
                path = src / f
                text = path.read_text()
                originals.setdefault(f, text)
                if text.count(old) != 1:
                    raise SystemExit(f"mutant {name}: anchor occurs {text.count(old)} times in {f}")
                path.write_text(text.replace(old, new))
            state, out = build_and_test()
        finally:
            for f, text in originals.items():
                (src / f).write_text(text)
        failed = sorted({f"{m.group(1)} [{m.group(2)}]" for m in map(FAILED_LINE.match, out.splitlines())
                         if m})
        if state == "no-build" and name.endswith("[build]"):
            killed += 1
            print(f"KILLED    {name}  <- the build refuses it")
        elif state == "fail":
            killed += 1
            print(f"KILLED    {name}  <- {', '.join(failed) or 'tests'}")
        elif state == "pass":
            survived += 1
            print(f"SURVIVED  {name}")
        else:
            broken += 1
            print(f"NO-BUILD  {name}")
            print(out[-2000:])
    state, _ = build_and_test()
    print(f"{killed} killed, {survived} survived, {broken} did not build; restored tree: {state}")
    sys.exit(0 if survived == 0 and broken == 0 and state == "pass" else 1)

