#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : mutations.py
# Created     : 2026-11-30
# Description : Prove protocol guards with independently compiled source mutations.
# =============================================================================
import argparse
import json
import pathlib
import shutil
import subprocess


MUTATIONS = [
    ("checksum", "src/frame.cpp", "received_!=sum_", "false", "frame", "bad checksum cannot reach dispatch"),
    ("bounds", "src/session.cpp", "if(!range(a,n) || n>(write?packet_limit:packet_limit/2))", "if(false && (!range(a,n) || n>(write?packet_limit:packet_limit/2)))", "session", "write bounds"),
    ("schema-size", "src/schema.cpp", "register_bytes_=size;", "register_bytes_=0;", "schema", "descriptor must size g packet"),
    ("no-ack", "src/session.cpp", "no_ack=true;", "no_ack=false;", "session", "no acknowledgments after negotiation"),
    ("stale-token", "src/session.cpp", "backend.write_registers(stop->state,general,values)", "backend.write_registers(std::get<stop_record>(backend.inspect()).state,general,values)", "session", "stale token cannot edit"),
    ("exactly-once", "src/session.cpp", "if(!no_ack && !unacked.empty() && event.data==last_request)", "if(false && !no_ack && !unacked.empty() && event.data==last_request)", "session", "unacknowledged duplicate is not reexecuted"),
    ("pre-access", "tests/synthetic.hpp", "if(config.postcommit)execute(pc,action.hart);", "if(true)execute(pc,action.hart);", "session", "pre-access watch stop"),
    ("terminal-admission", "src/session.cpp", "if(mutating && stop->terminal)", "if(false && mutating && stop->terminal)", "session", "protocol terminal guard refuses before target call"),
    ("point-capacity-admission", "src/session.cpp", "owned.size()>=caps.max_points", "false", "session", "protocol point capacity refuses before target call"),
    ("memory-write-admission", "src/session.cpp", "!r || !r->writable", "!r", "session", "protocol memory write capability refuses before target call"),
    ("memory-read-admission", "src/session.cpp", "!r || !r->readable", "!r", "session", "protocol memory read capability refuses before target call"),
    ("monitor-admission", "src/session.cpp", "if(!allowed)", "if(false && !allowed)", "session", "protocol monitor allow-list refuses before target call"),
    ("e-gpr-count", "src/schema.cpp", "(h.base==base_isa::e && h.gpr_count==16)", "(h.base==base_isa::e)", "schema", "invalid description accepted"),
    ("immutable-x0-schema", "src/schema.cpp", "r.architectural_index!=0 || !r.writable", "true", "schema", "invalid description accepted"),
    ("excess-register-data", "src/session.cpp", "if(decoded->size()!=expected)", "if(decoded->size()+1<expected)", "session", "whole-register write rejects excess data"),
    ("actual-loopback", "src/tcp.cpp", "htonl(INADDR_LOOPBACK)", "htonl(INADDR_ANY)", "transport", "actual socket must be bound only to loopback"),
    ("parked-disconnect-halt", "src/session.cpp", "if(s.running)s.backend.request_halt_all();", "s.backend.request_halt_all();", "session", "loss keeps the target parked"),
    ("parked-interrupt-halt", "src/session.cpp", "if(event.kind==wire_kind::interrupt){if(running)backend.request_halt_all();continue;}", "if(event.kind==wire_kind::interrupt){backend.request_halt_all();continue;}", "session", "parked Ctrl-C does not arm a halt"),
    ("frame-restart", "src/frame.cpp", "if(c=='$' && !escaped_)", "if(false && c=='$' && !escaped_)", "frame", "mid-frame start restarts packet"),
    ("write-watch-label", "src/session.cpp", 'current.reason==stop_kind::write_watch?"watch:"', 'current.reason==stop_kind::write_watch?"awatch:"', "session", "write-watch reply identifies write rather than access"),
    ("compressed-feature", "src/schema.cpp", '{"M","A","F","D","Zicsr","Zifencei"}', '{"M","A","C","F","D","Zicsr","Zifencei"}', "schema", "invalid description accepted"),
]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=pathlib.Path, required=True)
    parser.add_argument("--scratch", type=pathlib.Path, required=True)
    parser.add_argument("--cxx", default="/usr/bin/g++")
    args = parser.parse_args()
    tests = pathlib.Path(__file__).resolve().parent
    args.scratch.mkdir(parents=True, exist_ok=True)
    results = {}
    for name, relative, before, after, test, message in MUTATIONS:
        root = args.scratch / name
        shutil.copytree(args.source, root, dirs_exist_ok=True)
        shutil.copytree(tests, root / "tests", dirs_exist_ok=True)
        path = root / relative
        text = path.read_text()
        assert text.count(before) == 1, (name, "mutation anchor changed")
        path.write_text(text.replace(before, after))
        binary = root / "mutant"
        command = [args.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root / "include")]
        sources = ["frame"] if test == "frame" else ["schema"] if test == "schema" else ["tcp"] if test == "transport" else ["frame", "schema", "session"]
        command += [str(root / "src" / (source + ".cpp")) for source in sources]
        command += [str(root / "tests" / (test + "_test.cpp")), "-o", str(binary)]
        build = subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
        (root / "build.log").write_text(build.stdout)
        assert build.returncode == 0, (name, build.stdout)
        run = subprocess.run([str(binary)], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=10)
        (root / "result.log").write_text(run.stdout)
        assert run.returncode == 1 and message in run.stdout, (name, run.returncode, run.stdout)
        results[name] = {"exit": run.returncode, "caught_by": run.stdout.strip()}
    (args.scratch / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    print("PROTOCOL_GUARD_MUTATIONS_PASS")


if __name__ == "__main__":
    main()
