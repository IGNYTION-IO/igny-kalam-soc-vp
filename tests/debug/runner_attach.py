#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : runner_attach.py
# Created     : 2026-12-05
# Description : Exercise an attached firmware run through managed GDB.
# =============================================================================
"""Run with igny using a built simulator and firmware built with -g -Og."""
import argparse
from pathlib import Path
import re
import selectors
import socket
import subprocess
import sys
import time


def await_endpoint(child):
    with selectors.DefaultSelector() as ready:
        ready.register(child.stderr, selectors.EVENT_READ)
        if not ready.select(10):
            raise AssertionError("runner did not report a GDB endpoint")
    line = child.stderr.readline().strip()
    match = re.fullmatch(rb"GDB_ENDPOINT 127\.0\.0\.1:([1-9][0-9]*)", line)
    if not match:
        raise AssertionError(f"invalid GDB endpoint: {line!r}")
    return int(match[1])


def gdb(gdb_path, elf, port, *commands):
    args = [gdb_path, "-q", "-nx", "-batch", elf]
    for command in ("set confirm off", f"target remote 127.0.0.1:{port}", *commands):
        args.extend(("-ex", command))
    return subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15)


def terminate(child):
    if child.poll() is None:
        child.terminate()
        try:
            child.wait(timeout=5)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait(timeout=5)

def response(stream):
    byte = stream.read(1)
    while byte == b"+":
        byte = stream.read(1)
    assert byte == b"$", f"missing RSP frame: {byte!r}"
    payload = bytearray()
    while (byte := stream.read(1)) != b"#":
        assert byte and len(payload) < 4096, "unterminated stop reply"
        payload.extend(byte)
    checksum = stream.read(2)
    assert checksum == f"{sum(payload) & 255:02x}".encode(), checksum
    return bytes(payload)


def prove_interrupt_and_cancel(args, rung, proof):
    # The simulator is started on a known port so this client can connect
    # without waiting for the readiness line.
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1", 0))
        address = reservation.getsockname()
    invocation = [sys.executable, "-I", "-B", args.runner, "run", args.firmware / "blink.elf",
                  "--preset", rung, "--simulator", args.simulator, "--gdb", "--gdb-port", str(address[1])]
    with subprocess.Popen(invocation, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child:
        try:
            deadline = time.monotonic() + 2
            while True:
                try:
                    peer = socket.create_connection(address, timeout=2)
                    break
                except ConnectionRefusedError:
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(.005)
            with peer, peer.makefile("rb") as stream:
                before = time.monotonic()
                peer.sendall(b"$?#3f")
                attached = response(stream)
                ready_seconds = time.monotonic() - before
                assert attached.startswith(b"T05") and b"20:00000000;" in attached, attached
                assert ready_seconds < 2 and await_endpoint(child) == address[1]

                # A Ctrl-C received while parked must not interrupt the next
                # single step. One received after continue must interrupt it.
                peer.sendall(b"+\x03$s#73")
                stepped = response(stream)
                assert stepped.startswith(b"T05") and b"20:04000000;" in stepped, stepped
                peer.sendall(b"+$c#63\x03")
                interrupted = response(stream)
                assert interrupted.startswith(b"T02"), interrupted
                peer.sendall(b"+")
                child.terminate()
                output, errors = child.communicate(timeout=8)
                (proof / f"interrupt-{rung}.log").write_bytes(
                    f"ready_seconds={ready_seconds:.6f}\n".encode() + attached + b"\n"
                    + stepped + b"\n" + interrupted + b"\n" + output + errors)
                assert child.returncode == 4 and b"the run was cancelled" in errors, (output, errors)
            with socket.socket() as probe:
                assert probe.connect_ex(address) != 0, "listener survived cancellation"
        finally:
            terminate(child)
    print("GDB_RUNNER_INTERRUPT_AND_CANCEL_PASS", rung, flush=True)


def prove_run(args, firmware, rung, proof):
    elf = args.firmware / (firmware + ".elf")
    command = [sys.executable, "-I", "-B", args.runner, "run", elf,
               "--preset", rung, "--simulator", args.simulator]
    plain = subprocess.run(command, capture_output=True, timeout=20, check=True)
    expected = "GPIO_OE" if firmware == "blink" else "cycle0"
    source = args.firmware_source / "demos" / f"{firmware}.c"
    line, = [number for number, content in enumerate(source.read_text().splitlines(), 1)
             if content.lstrip().startswith("GPIO_OE =" if firmware == "blink" else "uint64_t cycle0 =")]
    for mode in ("exit", "detach", "reconnect", "kill"):
        options = [*command, "--gdb"]
        if mode == "detach":
            options += ["--gdb-port", str(port)]
        with subprocess.Popen(options, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child:
            try:
                endpoint = await_endpoint(child)
                if mode == "detach":
                    assert endpoint == port, "fixed port was not reused"
                port = endpoint
                if mode == "exit":
                    collision = subprocess.run([*options, "--gdb-port", str(port)], capture_output=True, timeout=10)
                    assert collision.returncode == 2 and b"is in use" in collision.stderr, collision.stderr
                if mode == "reconnect":
                    with socket.create_connection(("127.0.0.1", port), timeout=2) as peer:
                        with peer.makefile("rb") as stream:
                            peer.sendall(b"$?#3f")
                            stopped = response(stream)
                            assert stopped.startswith(b"T05") and b"20:00000000;" in stopped, stopped
                            peer.sendall(b"+")

                actions = ("printf \"ATTACH_PC=%u\\n\", $pc", f"break {source.name}:{line}",
                           "continue", "info registers pc", "x/1wx $pc", "next", "step",
                           "delete breakpoints",
                           {"exit": "continue", "detach": "detach", "reconnect": "continue", "kill": "kill"}[mode])
                client = gdb(args.gdb, elf, port, *actions)
                (proof / f"{firmware}-{rung}-{mode}.gdb.log").write_bytes(client.stdout)
                assert client.returncode == 0, client.stdout
                assert b"ATTACH_PC=0" in client.stdout and b"Breakpoint 1," in client.stdout, client.stdout
                assert expected.encode() in client.stdout, client.stdout
                output, errors = child.communicate(timeout=15)
                (proof / f"{firmware}-{rung}-{mode}.runner.log").write_bytes(output + errors)
                if mode == "kill":
                    assert child.returncode == 4 and b"debugger killed the run" in errors, (output, errors)
                else:
                    assert child.returncode == 0 and output == plain.stdout, (output, plain.stdout, errors)
                    if mode in ("exit", "reconnect"):
                        assert b"exited normally" in client.stdout, client.stdout
            finally:
                terminate(child)
    print("GDB_RUNNER_ATTACH_PASS", rung, firmware, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("runner", "simulator", "gdb", "firmware", "firmware-source", "scratch"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    args.scratch.mkdir(parents=True, exist_ok=False)
    for rung in ("ut", "lt"):
        for firmware in ("counters", "blink"):
            prove_run(args, firmware, rung, args.scratch)
        prove_interrupt_and_cancel(args, rung, args.scratch)


if __name__ == "__main__":
    main()
