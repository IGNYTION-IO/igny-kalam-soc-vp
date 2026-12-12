#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : client_checks.py
# Created     : 2026-11-30
# Description : Independent byte client and real GDB qualification of the RSP server.
# =============================================================================
import argparse
import hashlib
import json
import pathlib
import select
import re
import socket
import subprocess
import time
import xml.etree.ElementTree as ET


def frame(payload):
    if isinstance(payload, str):
        payload = payload.encode()
    wire = bytearray()
    for value in payload:
        if value in b"#$}*":
            wire.extend((125, value ^ 32))
        else:
            wire.append(value)
    return b"$" + wire + b"#" + f"{sum(wire) & 255:02x}".encode()


class Peer:
    def __init__(self, address):
        self.socket = socket.create_connection(address, timeout=3)
        self.socket.settimeout(3)
        self.no_ack = False

    def byte(self):
        byte = self.socket.recv(1)
        assert byte, "unexpected connection close"
        return byte

    def packet(self, acknowledge=True):
        start = self.byte()
        while start == b"+":
            start = self.byte()
        assert start == b"$", start
        raw = bytearray()
        escaped = False
        while True:
            byte = self.byte()
            if byte == b"#" and not escaped:
                break
            raw += byte
            if escaped:
                escaped = False
            elif byte == b"}":
                escaped = True
        checksum = self.byte() + self.byte()
        assert int(checksum, 16) == sum(raw) & 255
        decoded = bytearray()
        index = 0
        while index < len(raw):
            value = raw[index]
            if value == 125:
                index += 1
                value = raw[index] ^ 32
            decoded.append(value)
            index += 1
        if acknowledge and not self.no_ack:
            self.socket.sendall(b"+")
        return bytes(decoded)

    def send(self, payload, fragmented=False):
        data = frame(payload)
        if fragmented:
            for byte in data:
                self.socket.sendall(bytes([byte]))
        else:
            self.socket.sendall(data)

    def request(self, payload, fragmented=False):
        self.send(payload, fragmented)
        return self.packet()

    def monitor(self, command):
        self.send("qRcmd," + command.encode().hex())
        output = b""
        while True:
            packet = self.packet()
            if packet == b"OK":
                return output.decode()
            assert packet.startswith(b"O"), packet
            output += bytes.fromhex(packet[1:].decode())

    def xml(self, kind, annex):
        offset = 0
        document = b""
        while True:
            packet = self.request(f"qXfer:{kind}:read:{annex}:{offset:x},80")
            assert packet[:1] in (b"m", b"l"), packet
            document += packet[1:]
            offset += len(packet) - 1
            if packet[:1] == b"l":
                return ET.fromstring(document)

    def close(self):
        self.socket.close()


class Fixture:
    def __init__(self, server, root, name, options):
        self.root = root / name
        self.root.mkdir(parents=True, exist_ok=True)
        self.state_path = self.root / "state.json"
        self.stderr = (self.root / "server.stderr").open("w")
        self.process = subprocess.Popen(
            [str(server), "--state", str(self.state_path), "--log", str(self.root / "packets.log"), *options],
            stdout=subprocess.PIPE, stderr=self.stderr, text=True,
        )
        try:
            ready, _, _ = select.select([self.process.stdout], [], [], 5)
            assert ready, "server did not announce endpoint"
            endpoint = self.process.stdout.readline().strip()
            assert endpoint.startswith("127.0.0.1:"), endpoint
            self.address = ("127.0.0.1", int(endpoint.split(":")[1]))
        except BaseException:
            self.abort()
            raise

    def finish(self):
        code = self.process.wait(timeout=5)
        self.stderr.close()
        assert code == 0, (self.root / "server.stderr").read_text()
        return json.loads(self.state_path.read_text())

    def abort(self):
        if self.process.poll() is None:
            self.process.terminate()
            self.process.wait(timeout=3)
        self.stderr.close()

    def packets(self):
        return (self.root / "packets.log").read_text()


def byte_suite(server, root, count):
    fixture = Fixture(server, root, f"bytes-{count}", ["--gprs", str(count), "--two-harts", "--idle"])
    peer = Peer(fixture.address)
    try:
        assert b"PacketSize=1000" in peer.request("qSupported")
        target = peer.xml("features", "target.xml")
        registers = target.findall("./feature/reg")
        assert len(registers) == count + 1
        assert [int(r.attrib["regnum"]) for r in registers] == list(range(count)) + [32]
        memory = peer.xml("memory-map", "")
        assert [int(r.attrib["start"], 0) for r in memory] == [0, 0x100, 0x480]
        assert peer.request("p1", fragmented=True) == b"01100000"
        assert peer.request("p10" if count == 16 else "p21") == b"E02"
        peer.send("P1=78563412")
        assert peer.packet(acknowledge=False) == b"OK"
        peer.socket.sendall(b"-")
        assert peer.packet(acknowledge=False) == b"OK"
        peer.send("P1=78563412")
        assert peer.packet(acknowledge=False) == b"OK"
        peer.socket.sendall(b"+")
        assert peer.request("p1") == b"78563412"
        values = peer.request("g")
        assert len(values) == (count + 1) * 8
        assert peer.request(b"G" + values[:8] + b"efbeadde" + values[16:]) == b"OK"
        assert peer.request("p1") == b"efbeadde"
        second = socket.create_connection(fixture.address, timeout=3)
        second.settimeout(3)
        assert second.recv(1) == b"", "second simultaneous client must be refused"
        second.close()
        assert peer.request("G01000000" + values[8:].decode()) == b"E03"
        assert peer.request("p1") == b"efbeadde"
        assert peer.request("Hg7") == b"OK"
        assert peer.request("p1") == b"01100000"
        assert peer.request("Hg1") == b"OK"
        assert peer.request("T7") == b"OK" and peer.request("T2") == b"E02"
        assert peer.request("X100,5:".encode() + b"#$}*\x03", fragmented=True) == b"OK"
        assert peer.request("m100,5") == b"23247d2a03"
        peer.socket.sendall(b"$P1=02000000#00")
        assert peer.byte() == b"-"
        assert peer.request("p1") == b"efbeadde"
        oversize = b"a" * 4097
        peer.socket.sendall(b"$" + oversize + b"#" + f"{sum(oversize) & 255:02x}".encode())
        assert peer.byte() == b"-"
        assert peer.request("Mffffffffffffffff,2:0000") == b"E02"
        assert peer.request("M1ff,2:0000") == b"E03"
        assert "atomic memory writes" in peer.monitor("rsp last-refusal")
        peer.socket.sendall(frame("p1") + frame("p2"))
        assert peer.packet() == b"efbeadde"
        assert peer.packet() == b"02100000"
        assert peer.request("QStartNoAckMode") == b"OK"
        peer.no_ack = True
        assert peer.request("p1") == b"efbeadde"
        peer.send("c")
        peer.socket.sendall(b"\x03")
        assert peer.packet().startswith(b"T02")
        assert peer.request("D") == b"OK"
        peer.close()
        state = fixture.finish()
        assert state["executed"] == [] and state["memory_writes"] == 1 and state["register_writes"] == 2
        assert state["registers"]["1"] == 0xDEADBEEF
        return state
    except BaseException:
        peer.close()
        fixture.abort()
        raise


def direct_point(server, root, kind):
    fixture = Fixture(server, root, f"direct-point-{kind}", [])
    peer = Peer(fixture.address)
    try:
        address = 0 if kind in (0, 1) else 0x100
        assert peer.request(f"Z{kind},{address:x},4") == b"OK"
        peer.send("c")
        stop = peer.packet()
        assert b"20:00000000;" in stop, stop
        assert "executed=0 effects=0" in peer.monitor("stats")
        peer.send("s")
        assert b"20:04000000;" in peer.packet()
        assert "executed=1 effects=1" in peer.monitor("stats")
        peer.send("c")
        assert peer.packet() == b"W00"
        peer.close()
        state = fixture.finish()
        assert state["executed"] == [0, 4, 8] and state["effects"] == 1 and state["sentinels"] == 1
        return state
    except BaseException:
        peer.close()
        fixture.abort()
        raise


def reconnect(server, root):
    fixture = Fixture(server, root, "reconnect", ["--idle"])
    peer = Peer(fixture.address)
    try:
        assert peer.request("QStartNoAckMode") == b"OK"
        peer.no_ack = True
        assert peer.request("Z1,0,4") == b"OK"
        peer.send("c")
        peer.close()
        time.sleep(0.05)
        peer = Peer(fixture.address)
        peer.send("?")
        assert peer.byte() == b"+", "new connection must restart in acknowledgment mode"
        assert peer.packet().startswith(b"T02")
        assert peer.request("D") == b"OK"
        peer.close()
        state = fixture.finish()
        assert state["connections"] == 2 and state["executed"] == [] and state["halt_requests"] == 1 and state["points"] == 0
        return state
    except BaseException:
        peer.close()
        fixture.abort()
        raise


def capacity_recovery(server, root):
    fixture = Fixture(server, root, "capacity-recovery", ["--idle"])
    peer = Peer(fixture.address)
    try:
        assert peer.request("Z1,0,4") == b"OK"
        assert peer.request("QStartNoAckMode") == b"OK"
        peer.no_ack = True
        peer.socket.sendall(frame("g") * 800)
        received = 0
        while True:
            chunk = peer.socket.recv(4096)
            if not chunk:
                break
            received += len(chunk)
            assert received < 1024 * 1024, "overflow drain must be bounded"
        peer.close()
        assert fixture.process.poll() is None, "capacity overflow must retain composition for reconnect"
        peer = Peer(fixture.address)
        peer.send("?")
        assert peer.byte() == b"+", "capacity recovery must reset no-ack negotiation"
        assert peer.packet().startswith(b"T05"), "parked recovery must retain the previous stop"
        assert peer.request("D") == b"OK"
        peer.close()
        state = fixture.finish()
        assert state["connections"] == 2 and state["halt_requests"] == 0
        assert state["points"] == 0 and state["executed"] == []
        return state
    except BaseException:
        peer.close()
        fixture.abort()
        raise


def gdb_case(server, gdb, root, name, options, commands, expected_code=0):
    fixture = Fixture(server, root, name, options)
    common = ["set pagination off", "set confirm off", "set remotetimeout 3", "set architecture riscv:rv32", f"target remote {fixture.address[0]}:{fixture.address[1]}"]
    command = [str(gdb), "-q", "-nx", "-batch"]
    for statement in common + commands:
        command.extend(["-ex", statement])
    (fixture.root / "commands.json").write_text(json.dumps(command, indent=2) + "\n")
    try:
        run = subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15)
        output = run.stdout
        (fixture.root / "gdb.log").write_text(output)
        if expected_code is not None:
            assert run.returncode == expected_code, output
        state = fixture.finish()
        return state, output, fixture.packets()
    except BaseException:
        fixture.abort()
        raise


def gdb_suite(server, gdb, root, gprs):
    def run_case(name, options, commands, expected_code=0):
        return gdb_case(server, gdb, root, name, ["--gprs", str(gprs)] + options, commands, expected_code)

    results = {}
    for count in (16, 32):
        commands = [
            'printf "RA=%u SP=%u X8=%u X15=%u PC=%u\\n",$ra,$sp,$x8,$x15,$pc',
            "set $ra=0x12345678", 'printf "EDIT_RA=%u\\n",$ra',
            "p $x16" if count == 16 else 'printf "X31=%u\\n",$x31', "detach",
        ]
        state, output, _ = run_case(f"gdb-layout-{count}", ["--gprs", str(count), "--idle"], commands)
        assert "RA=4097 SP=4098 X8=4104 X15=4111 PC=32" in output, output
        assert "EDIT_RA=305419896" in output, output
        assert ("void" in output) if count == 16 else ("X31=4127" in output)
        assert state["registers"]["1"] == 0x12345678
        results[f"layout-{count}"] = state
    for mode in ("off", "on"):
        state, output, packets = run_case(f"gdb-break-{mode}", ["--no-patch"], [f"set breakpoint always-inserted {mode}", "break *0x4", "continue", 'printf "BREAK_PC=%u\\n",$pc', "continue"])
        assert "BREAK_PC=4" in output and state["executed"] == [0, 4, 8], output
        assert "5a312c342c34" in packets, "ordinary break must use Z1 in ROM"
        results[f"break-{mode}"] = state
    for name, options, command, visible in [
        ("readable-watch", [], "watch", True),
        ("readable-awatch", [], "awatch", True),
        ("readable-rwatch", ["--read"], "rwatch", True),
        ("gap-watch", ["--address", "480", "--omit-map", "--legacy-watch"], "watch", False),
        ("gap-awatch", ["--address", "480", "--omit-map"], "awatch", True),
        ("mapped-wo-watch", ["--address", "480", "--unreadable", "--legacy-watch"], "watch", False),
        ("mapped-wo-awatch", ["--address", "480", "--unreadable"], "awatch", True),
        ("mapped-readable-watch", ["--address", "480"], "watch", True),
        ("unchanged-watch", ["--unchanged"], "watch", False),
        ("postcommit-fault", ["--postcommit"], "watch", False),
    ]:
        address = "480" if "--address" in options else "100"
        commands = [f"{command} *(unsigned int*)0x{address}", "continue"]
        if visible:
            commands.extend(['printf "WATCH_PC=%u\\n",$pc', "monitor stats", "kill"])
        elif name == "postcommit-fault":
            commands.extend(['printf "POST_PC=%u\\n",$pc', "monitor stats", "kill"])
        else:
            commands.append('printf "POST_PC=%u\\n",$pc')
        state, output, _ = run_case(name, options, commands, expected_code=None)
        if visible:
            assert "WATCH_PC=4" in output and "executed=1 effects=1" in output, output
            assert state["sentinels"] == 0 and state["effects"] == 1
        elif name == "postcommit-fault":
            assert "POST_PC=8" in output and state["sentinels"] == 1 and not state["terminal"], output
        else:
            assert state["sentinels"] == 1 and state["terminal"], output
            assert "WATCH_PC=4" not in output
        results[name] = state
    state, output, _ = run_case("wo-refusal-recovery", ["--address", "480", "--unreadable"], ["watch *(unsigned int*)0x480", "continue", "monitor rsp last-refusal", "monitor stats", "delete 1", "awatch *(unsigned int*)0x480", "continue", 'printf "RECOVERED_PC=%u\\n",$pc', "kill"], expected_code=None)
    assert "value is not debug-readable; use awatch" in output and "executed=0 effects=0" in output and "RECOVERED_PC=4" in output, output
    assert state["effects"] == 1 and state["sentinels"] == 0
    results["refusal-recovery"] = state
    state, output, _ = run_case("wo-exit-watch", ["--address", "480", "--unreadable", "--exit"], ["watch *(unsigned int*)0x480", "continue", "monitor stats", "kill"], expected_code=None)
    assert "executed=0 effects=0" in output and state["exits"] == 0 and state["executed"] == [], output
    results["exit-watch"] = state
    state, output, _ = run_case("wo-exit-awatch", ["--address", "480", "--unreadable", "--exit"], ["awatch *(unsigned int*)0x480", "continue"])
    assert state["executed"] == [0, 4] and state["exits"] == 1 and state["sentinels"] == 0, output
    results["exit-awatch"] = state
    state, output, _ = run_case("exit-hbreak", ["--address", "480", "--unreadable", "--exit"], ["hbreak *0x4", "continue", 'printf "PRE_EXIT_PC=%u\\n",$pc', "continue"])
    assert "PRE_EXIT_PC=4" in output and state["executed"] == [0, 4] and state["exits"] == 1, output
    results["exit-hbreak"] = state
    return results


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--server", type=pathlib.Path, required=True)
    parser.add_argument("--gdb", type=pathlib.Path, required=True)
    parser.add_argument("--scratch", type=pathlib.Path, required=True)
    args = parser.parse_args()
    args.scratch.mkdir(parents=True, exist_ok=True)
    version = subprocess.check_output([str(args.gdb), "--version"], text=True)
    assert re.search(r"\b15\.1\b", version.splitlines()[0]), version
    tools = {"gdb_version": version, "gdb": str(args.gdb.resolve()),
             "gdb_sha256": hashlib.sha256(args.gdb.resolve().read_bytes()).hexdigest(),
             "server_sha256": hashlib.sha256(args.server.read_bytes()).hexdigest()}
    (args.scratch / "tools.json").write_text(json.dumps(tools, indent=2) + "\n")
    results = {f"bytes-{n}": byte_suite(args.server, args.scratch, n) for n in (16, 32)}
    results.update({f"direct-{k}": direct_point(args.server, args.scratch, k) for k in (0, 1, 2, 4)})
    results["reconnect"] = reconnect(args.server, args.scratch)
    results["capacity-recovery"] = capacity_recovery(args.server, args.scratch)
    for gprs in (16, 32):
        results.update({f"gdb{gprs}/{name}": state for name, state in gdb_suite(args.server, args.gdb, args.scratch / f"gdb{gprs}", gprs).items()})
    (args.scratch / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    print("BYTE_CLIENT_AND_GDB_PASS")


if __name__ == "__main__":
    main()
