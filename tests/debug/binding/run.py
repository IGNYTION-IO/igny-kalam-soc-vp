#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : run.py
# Created     : 2026-12-01
# Description : Run the CPU binding proof with the delivered managed build.
# =============================================================================
import argparse
import json
from pathlib import Path
import platform
import shlex
import statistics
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def compile_binary(build, source_name, output, libraries=(), binding_source=None):
    entries = json.loads((build / "compile_commands.json").read_text())
    [entry] = [item for item in entries if item["file"].endswith("/tests/platform/simctl/main.cpp")]
    compile_command = entry.get("arguments") or shlex.split(entry["command"])
    objects = []
    for source in (binding_source or ROOT / "debug/kalam/binding.cpp", Path(__file__).with_name(source_name)):
        command = compile_command.copy()
        command[command.index(entry["file"])] = str(source)
        obj = build / f"{output}-{source.stem}.o"
        command[command.index("-o") + 1] = str(obj)
        command[1:1] = ["-I", str(ROOT / "debug/rsp/include"), "-I", str(ROOT / "debug/kalam/include")]
        subprocess.run(command, cwd=entry["directory"], check=True)
        objects.append(str(obj))
    link = shlex.split((build / "CMakeFiles/kalam_simctl_integration_test.dir/link.txt").read_text())
    index = next(i for i, arg in enumerate(link) if arg.endswith("simctl/main.cpp.o"))
    link[index:index + 1] = objects
    binary = build / output
    link[link.index("-o") + 1] = str(binary)
    subprocess.run(link + [str(lib) for lib in libraries], cwd=build, check=True)
    return binary


def prove_faults(build):
    source = (ROOT / "debug/kalam/binding.cpp").read_text()
    drain = """    drain();
    if (!gate->terminal) soc_.domain.settle(gate->cycle);
    drain();"""
    faults = (
        ("skip-drain", drain, """    if (!gate->terminal) soc_.domain.settle(gate->cycle);
    if (gate->terminal) drain();""", "watch", ("drain current-time systemc activity",)),
        ("stopped-time", "    if (stop) return validate_watch_stop(translate(*stop, cpu.result()));",
         """    if (stop) {
        if (!stop->terminal) sc_core::sc_start(sc_core::sc_time(1, sc_core::SC_NS));
        return validate_watch_stop(translate(*stop, cpu.result()));
    }""", "stepped", ("real kernel closing edge",)),
        ("advancing-memory",
         "    r::bytes value(length);",
         """    if (address == dmem_base + 1)
        soc_.dmem_view().engine_for_test().advance_to(soc_.cpu0.inspect().cycles + 3);
    r::bytes value(length);""", "watch", ("control-unpublished",)),
    )
    for name, anchor, changed, scenario, expected in faults:
        if source.count(anchor) != 1:
            raise RuntimeError(f"mutation anchor changed: {name}")
        mutant = build / f"binding-{name}.cpp"
        mutant.write_text(source.replace(anchor, changed))
        binary = compile_binary(build, "main.cpp", f"binding-{name}", binding_source=mutant)
        run = subprocess.run([binary, "lt", scenario], capture_output=True, text=True, timeout=20)
        output = run.stdout + run.stderr
        (build / f"binding-{name}.log").write_text(output)
        if name == "stopped-time" and run.returncode == 0:
            baseline = (build / "binding-lt-stepped.log").read_text().split("FINAL\n", 1)[1]
            if output.split("FINAL\n", 1)[1] == baseline:
                raise RuntimeError("stopped-time mutation survived trace/time comparison")
        elif run.returncode != 1 or (expected and not any(term in output.lower() for term in expected)):
            raise RuntimeError(f"mutation {name} did not fail as expected\n{output}")
        print("BINDING_MUTATION_CAUGHT", name)


def run_wire(binary, gdb, rung, build):
    with (build / f"binding-wire-{rung}.stderr").open("w") as errors:
        process = subprocess.Popen([binary, rung], stdout=subprocess.PIPE, text=True, stderr=errors)
        try:
            startup = []
            for line in process.stdout:
                startup.append(line)
                if line.startswith("GDB_ENDPOINT "):
                    endpoint = line.split()[1]
                    break
            else:
                raise RuntimeError("target did not announce an endpoint")
            commands = (
                "set confirm off", "set remotetimeout 3", "set architecture riscv:rv32", "set debug remote 1",
                f"target remote {endpoint}", "watch *(unsigned char*)0x10000001", "continue",
                'printf "WATCH_PC=%u\\n",$pc', "monitor cci get soc.quantum_cycles", "continue",
            )
            invoke = [str(gdb), "-nx", "-q", "-batch"]
            for command in commands:
                invoke.extend(("-ex", command))
            client = subprocess.run(invoke, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, timeout=12)
            (build / f"binding-wire-{rung}.gdb").write_text(client.stdout)
            out, _ = process.communicate(timeout=4)
            server = "".join(startup) + out
            (build / f"binding-wire-{rung}.target").write_text(server)
            if (client.returncode != 0 or "WATCH_PC=12" not in client.stdout
                    or "New value = 65" not in client.stdout
                    or "20:08000000;watch:10000001;" not in client.stdout):
                raise RuntimeError(client.stdout)
            if process.returncode != 0 or f"BINDING_WIRE_TARGET_PASS {rung}" not in server:
                raise RuntimeError(server)
            print("BINDING_WIRE_PASS", rung)
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=3)


def main():
    parser = argparse.ArgumentParser(description="Build and run on the managed SystemC platform build")
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--rsp-build", type=Path)
    parser.add_argument("--gdb", type=Path)
    parser.add_argument("--firmware", type=Path)
    parser.add_argument("--mutations", action="store_true")
    args = parser.parse_args()
    if (args.rsp_build is None) != (args.gdb is None):
        parser.error("--rsp-build and --gdb are required together")
    build = args.build.resolve()
    binary = compile_binary(build, "main.cpp", "debug-binding-test")
    metrics = {"host": platform.platform(), "rungs": {}}
    for rung in ("ut", "lt"):
        for case in ("halt", "watch", "edit", "exit-wide"):
            run = subprocess.run([binary, rung, case], capture_output=True, text=True, timeout=20)
            if run.returncode != 0:
                raise RuntimeError(run.stdout + run.stderr)
            print(run.stdout.splitlines()[-1])
        results = []
        for case in ("common", "attach", "stepped"):
            run = subprocess.run([binary, rung, case], capture_output=True, text=True, timeout=20)
            if run.returncode != 0:
                raise RuntimeError(run.stdout + run.stderr)
            (build / f"binding-{rung}-{case}.log").write_text(run.stdout)
            results.append(run.stdout.split("FINAL\n", 1)[1])
        if len(set(results)) != 1:
            raise RuntimeError(f"{rung} traces or final state differed after debugger observations")
        print("BINDING_EQUIVALENCE_PASS", rung)
        if args.firmware:
            samples = {"plain-fw": [], "gate-fw": []}
            outputs = []
            for trial in range(12):
                for case in tuple(samples)[::1 if trial % 2 == 0 else -1]:
                    run = subprocess.run([binary, rung, case, args.firmware.resolve()], capture_output=True,
                                         text=True, timeout=20)
                    if run.returncode != 0:
                        raise RuntimeError(run.stdout + run.stderr)
                    output = run.stdout.split("HOST_NS ", 1)[1]
                    timing, outcome = output.split("\nFINAL\n", 1)
                    samples[case].append(int(timing))
                    outputs.append(outcome)
            if len(set(outputs)) != 1:
                raise RuntimeError(f"{rung} ordinary and gated firmware outcomes differed")
            retired = int(outputs[0].splitlines()[0].split()[1])
            medians = {case: statistics.median(timings) for case, timings in samples.items()}
            metrics["rungs"][rung] = {
                "samples_ns": samples, "median_ns": medians, "outcome": outputs[0],
                "retirements_per_host_second": {case: retired * 1e9 / ns for case, ns in medians.items()},
            }
            print("BINDING_FIRMWARE_PASS", rung)
    if args.firmware:
        (build / "binding-metrics.json").write_text(json.dumps(metrics, indent=2) + "\n")
    if args.mutations:
        prove_faults(build)
    if args.gdb:
        version = subprocess.check_output([args.gdb, "--version"], text=True).splitlines()[0]
        if " 15.1" not in version:
            raise RuntimeError(f"expected managed GDB 15.1: {version}")
        libs = [args.rsp_build.resolve() / name for name in ("libriscv_rsp_tcp.a", "libriscv_rsp.a")]
        wire = compile_binary(build, "wire.cpp", "debug-binding-wire", libs)
        for rung in ("ut", "lt"):
            for loss in ("parked", "running"):
                run = subprocess.run([wire, rung, loss], capture_output=True, text=True, timeout=10)
                if run.returncode != 0 or f"BINDING_LOSS_RECOVERY_PASS {rung} {loss}" not in run.stdout:
                    raise RuntimeError(run.stdout + run.stderr)
                print(f"BINDING_LOSS_RECOVERY_PASS {rung} {loss}")
            run_wire(wire, args.gdb, rung, build)


if __name__ == "__main__":
    main()
