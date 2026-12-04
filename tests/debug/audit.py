#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : audit.py
# Created     : 2026-11-30
# Description : Independence guard for the reusable protocol subtree and build closure.
# =============================================================================
import argparse
import json
import pathlib
import re
import shlex


def issues(text):
    # The exact mandatory source banner is the only product-name exception.
    lines = text.splitlines()
    if (len(lines) >= 8 and "Ignytion IO — DKSF-VP" in lines[1]
            and all(line.startswith("// ") for line in lines[:8])
            or len(lines) >= 8 and "Ignytion IO — DKSF-VP" in lines[1]
            and all(line.startswith("# ") for line in lines[:8])):
        lines = lines[8:]
    body = "\n".join(lines)
    problems = []
    if re.search(r"(?i)\b(kalam|systemc|cci|ignytion|dksf)\b", body):
        problems.append("product or simulation dependency")
    allowed = {
        "cstddef", "cstdint", "optional", "string", "variant", "vector", "memory",
        "functional", "string_view", "algorithm", "charconv", "cctype", "deque",
        "map", "set", "sstream", "stdexcept", "limits", "system_error", "cerrno",
        "arpa/inet.h", "fcntl.h", "poll.h", "sys/socket.h", "unistd.h",
        "target.hpp", "schema.hpp",
    }
    for include in re.findall(r'^\s*#\s*include\s*[<"]([^>"\n]+)[>"]', body, re.M):
        if include not in allowed and not re.fullmatch(r"riscv/debug/[a-z_]+\.hpp", include):
            problems.append("unapproved include: " + include)
    for call in re.findall(r"target_link_libraries\s*\(([^)]*)\)", body, re.I | re.S):
        if any(token not in {"riscv_rsp", "riscv_rsp_tcp", "PUBLIC", "PRIVATE", "INTERFACE"} for token in call.split()):
            problems.append("external link dependency")
    return problems


def audit(source, build):
    failures = []
    source = source.resolve()
    for path in sorted(source.rglob("*")):
        if path.is_file() and (path.suffix in (".cpp", ".hpp", ".cmake") or path.name == "CMakeLists.txt"):
            text = path.read_text()
            for problem in issues(text):
                failures.append(str(path.relative_to(source)) + ": " + problem)
            if "Copyright (c) 2026 Ignytion IO." not in "\n".join(text.splitlines()[:8]):
                failures.append(str(path) + ": source banner missing")
    commands = json.loads((build / "compile_commands.json").read_text())
    for entry in commands:
        args = shlex.split(entry["command"]) if "command" in entry else entry["arguments"]
        for index, argument in enumerate(args):
            if argument in ("-I", "-isystem", "-iquote"):
                include = pathlib.Path(args[index + 1])
            elif argument.startswith("-I"):
                include = pathlib.Path(argument[2:])
            elif argument.startswith("-isystem") and len(argument) > 8:
                include = pathlib.Path(argument[8:])
            else:
                continue
            if include.resolve() != source / "include":
                failures.append("foreign include path: " + str(include))
        if any(re.search(r"(?i)systemc|libcci|/sdk/", argument) for argument in args):
            failures.append("foreign compile dependency")
    for link in build.rglob("link.txt"):
        if re.search(r"(?i)systemc|libcci|/sdk/|-l(?:kalam|tlm)", link.read_text()):
            failures.append("foreign link dependency: " + str(link))
        for token in shlex.split(link.read_text()):
            if token.startswith("-l") or token.endswith((".a", ".so")):
                if pathlib.Path(token).name not in {"libriscv_rsp.a", "libriscv_rsp_tcp.a"}:
                    failures.append("nonstandard link input: " + token)
    permitted = (source, pathlib.Path(__file__).resolve().parent,
                 pathlib.Path("/usr/include"), pathlib.Path("/usr/lib/gcc"),
                 pathlib.Path("/usr/lib/linux/uapi"))
    headers = set()
    for dependency in build.rglob("*.o.d"):
        for token in dependency.read_text().replace("\\\n", " ").split():
            if token.startswith("/"):
                path = pathlib.Path(token).resolve()
                headers.add(str(path))
                if not any(path == root or root in path.parents for root in permitted):
                    failures.append("foreign header closure: " + str(path))
    assert not failures, "\n".join(failures)
    (build / "include-closure.json").write_text(json.dumps(sorted(headers), indent=2) + "\n")
    print("SOURCE_AND_BUILD_INDEPENDENCE_PASS")


def selftest():
    assert issues("#include <systemc>\n"), "forbidden dependency must be caught"
    assert issues("target_link_libraries(riscv_rsp PRIVATE SystemC::systemc)\n")
    assert issues("target_link_libraries(riscv_rsp PRIVATE vendor_sdk)\n")
    assert issues("namespace kalam {}\n")
    assert issues('#include "../../cpu/iss.hpp"\n')
    assert not issues('#include <vector>\n#include "riscv/debug/target.hpp"\n')
    print("INDEPENDENCE_GUARD_MUTATIONS_PASS")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--source", type=pathlib.Path)
    parser.add_argument("--build", type=pathlib.Path)
    args = parser.parse_args()
    if args.selftest:
        selftest()
    if args.source or args.build:
        assert args.source and args.build
        audit(args.source, args.build)


if __name__ == "__main__":
    main()
