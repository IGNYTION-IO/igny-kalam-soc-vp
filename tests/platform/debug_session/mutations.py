#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-12-19
# Description : Require PC authority tests to detect faults in the CPU hook.
# =============================================================================
"""Compile each product fault in a disposable detached worktree."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
ISS = "cpu/iss.cpp"
VIEW = "cpu/include/kalam/cpu/views.hpp"
SESSION = "platform/debug_session.cpp"
EDGE = "pc_unit_->edge(held, p.halt_ != halt_reason::none, p.pc_inputs_)"
ORDER = '''            if (rtl.pc != model_pc_)
                edge.difference = shadow_difference{"pc_unit.pc_o", rtl.pc, model_pc_};
            else if (rtl.halted != state_.halted)
                edge.difference = shadow_difference{"pc_unit.halted_o", rtl.halted, state_.halted};'''
REVERSED = '''            if (rtl.halted != state_.halted)
                edge.difference = shadow_difference{"pc_unit.halted_o", rtl.halted, state_.halted};
            else if (rtl.pc != model_pc_)
                edge.difference = shadow_difference{"pc_unit.pc_o", rtl.pc, model_pc_};'''
FAULTS = [
    ("halting pins", ISS, EDGE,
     "pc_unit_->edge(held, p.halt_ != halt_reason::none, p.halt_ != halt_reason::none ? pc_unit_rtl::inputs{} : p.pc_inputs_)", "pins"),
    ("idle halt", ISS, EDGE, "pc_unit_->edge(held, state_.halted, p.pc_inputs_)", "pins"),
    ("reset without hold", ISS, EDGE, "pc_unit_->edge(p.control_.boot_hold, p.halt_ != halt_reason::none, p.pc_inputs_)", "reset"),
    ("closing order", ISS, ORDER, REVERSED, "order"),
    ("RTL halt latch", ISS, "        state_.pc = rtl.pc;\n",
     "        state_.pc = rtl.pc; if (!shadow_pc_unit_ && !held) state_.halted = rtl.halted;\n", "halted"),
    ("RTL alignment", ISS, "        misaligned = rtl.misaligned;\n", "", "misaligned"),
    ("RTL link", ISS, "        pc4 = rtl.pc4;\n", "", "pc4"),
    ("RTL AUIPC", ISS, "decoded.lhs == src_a::pc ? p.pc_", "decoded.lhs == src_a::pc ? model_pc_", "auipc"),
    ("instruction halt PC", VIEW,
     "                if (core_.pc_unit_ && planned.cause() != halt_reason::none) rtl_halt_pc_ = edge.pc_before;\n", "", "halt_pc"),
    ("target refusal ordering", SESSION,
     "    impl_->soc.cpu0.require_debugger_view();\n    impl_->soc.cpu0.set_terminal_halts(false);\n",
     "    impl_->soc.cpu0.set_terminal_halts(false);\n    impl_->soc.cpu0.require_debugger_view();\n", "target"),
    ("unused ALU result", ISS, "p.pc_inputs_ = {decoded.pack(), taken, immediate, value};",
     "p.pc_inputs_ = {decoded.pack(), taken, immediate, (decoded.flags & jalr) ? value : 0};", "pins"),
    ("view lock", VIEW, "        pc_unit_view_.lock();\n", "", "lock"),
    ("late debugger admission", VIEW, "        if (debugger_admitted_) require_debugger_view();\n", "", "late"),
]


def run(command, **kwargs):
    return subprocess.run([str(item) for item in command], check=True, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    evidence = build / "pc-authority-mutations"
    evidence.mkdir(exist_ok=True)
    entries = json.loads((build / "compile_commands.json").read_text())
    commands = {Path(entry["file"]).resolve(): entry for entry in entries}
    sources = [ISS, SESSION, "tests/platform/debug_session/main.cpp"]
    with tempfile.TemporaryDirectory(prefix="kalam-pc-mutations-") as temporary:
        mutant = Path(temporary) / "worktree"
        run(["git", "-C", ROOT, "worktree", "add", "--detach", mutant, "HEAD"])
        try:
            for index, (name, file, before, after, case) in enumerate(FAULTS):
                path = mutant / file
                original = path.read_text()
                if original.count(before) != 1:
                    raise AssertionError("mutation anchor changed: " + name)
                path.write_text(original.replace(before, after))
                objects = []
                try:
                    for source in sources:
                        entry = commands[ROOT / source]
                        command = entry.get("arguments") or shlex.split(entry["command"])
                        command = [arg.replace(str(ROOT), str(mutant)) for arg in command]
                        obj = evidence / (str(index) + "-" + Path(source).name + ".o")
                        command[command.index("-o") + 1] = str(obj)
                        run(command, cwd=entry["directory"], capture_output=True)
                        objects.append(obj)
                finally:
                    path.write_text(original)
                link = shlex.split((build / "CMakeFiles/kalam_debug_session_test.dir/link.txt").read_text())
                link = [arg for arg in link if not arg.startswith("-Wl,--dependency-file=")]
                binary = evidence / ("fault-" + str(index))
                link[link.index("-o") + 1] = str(binary)
                position = next(i for i, arg in enumerate(link) if arg.endswith("main.cpp.o"))
                link[position:position + 1] = [str(obj) for obj in objects]
                run(link, cwd=build, capture_output=True)
                for rung in ("ut", "lt"):
                    test = ["pc_late", rung, "target"] if case == "late" else ["pc_authority", rung, case]
                    result = subprocess.run([binary, *test], text=True, capture_output=True, timeout=30)
                    (evidence / (str(index) + "-" + rung + ".log")).write_text(result.stdout + result.stderr)
                    if result.returncode != 1 or "DEBUG_SESSION_ASSERT" not in result.stderr:
                        raise AssertionError(f"fault survived or failed outside assertion: {name} {rung}\n{result.stdout}{result.stderr}")
                print("PC_AUTHORITY_MUTATION_CAUGHT", index, name, flush=True)
        finally:
            run(["git", "-C", ROOT, "worktree", "remove", "--force", mutant])
    print("PC_AUTHORITY_MUTATIONS_PASS", len(FAULTS), flush=True)


if __name__ == "__main__":
    main()
