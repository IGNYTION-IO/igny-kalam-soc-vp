# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : check_views.py
# Created     : 2026-11-14
# Description : Mechanical guards for the IP views and owned sources.
# =============================================================================
"""Mechanical guards for ip/ (Kalam IP contract 3).

1. A view (UT, LT or CX wrapper) holds no register decode, value or effect logic: no view source
   includes a generated register header, names a generated register namespace, or calls the bank's
   decode and effect functions. The function lives in the core and the shared engine.
2. ip/, devices/ and their tests carry no internal project names or review identifiers. The names
   are kept encoded here so this file does not itself contain them.

Usage: python3 -I check_views.py <repository root>
"""
import codecs
import pathlib
import re
import sys

root = pathlib.Path(sys.argv[1]).resolve()
failures = []

views = [root / "ip/common/src/view.cpp", root / "ip/common/include/kalam/ip/view.hpp"]
views += sorted(root.glob("ip/*/src/*_views.cpp"))
views += sorted(root.glob("ip/*/include/kalam/ip/*/*_views.hpp"))
if len(views) < 4 or not all(v.is_file() for v in views):
    failures.append("view sources not found where the guard expects them")

view_rules = [
    (re.compile(r'#\s*include\s*[<"]kalam/regs/generated/'), "includes a generated register header"),
    (re.compile(r"\bregs::(gpio|counters|simctl|memory|spi\w*|i2c\w*|ksb\w*)::"),
     "names a generated register namespace"),
    (re.compile(r"\b(decode|plan_write|apply_hw|apply|has_read_effect|computed_value)\s*\("),
     "calls register decode or effect logic"),
    (re.compile(r"\b(write_effect|read_effect)::"), "uses a register effect"),
]
for path in views:
    if not path.is_file():
        continue
    for number, line in enumerate(path.read_text().splitlines(), 1):
        code = line.split("//", 1)[0]
        for pattern, why in view_rules:
            if pattern.search(code):
                failures.append(f"{path.relative_to(root)}:{number}: view {why}: {line.strip()}")

def word(encoded):
    return codecs.decode(encoded, "rot13")


names = re.compile(
    "|".join([word("sver") + "-?" + word("jvat"), r"\b" + word("SJT") + r"\b",
              r"\b" + word("onfnygvp") + r"\b", word("erabqr"),
              r"\b(CC[ICR]|CO[IRC])-[0-9]{3}\b"]),
    re.IGNORECASE)
for base in (root / "ip", root / "tests/ip", root / "devices", root / "tests/devices"):
    for path in sorted(base.rglob("*")) if base.is_dir() else []:
        if not path.is_file() or path.suffix not in {".cpp", ".hpp", ".h", ".py", ".md", ".txt"}:
            continue
        for number, line in enumerate(path.read_text().splitlines(), 1):
            if names.search(line):
                failures.append(f"{path.relative_to(root)}:{number}: internal name")

for f in failures:
    print("GUARD", f)
print(f"checked {len(views)} view sources; {len(failures)} failure(s)")
sys.exit(1 if failures else 0)
