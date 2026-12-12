# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : board_checks.py
# Created     : 2026-12-11
# Description : Check the demo board through the firmware runner.
# =============================================================================
import argparse
import errno
import os
from pathlib import Path
import pty
import re
import select
import signal
import struct
import subprocess
import sys
import termios
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from run_checks import COMPONENTS, MAKE, ROOT, code, elf
sys.path.insert(0, str(ROOT / 'vp'))
import live_console  # noqa: E402


def run(firmware, simulator, *options, preset='lt'):
    return subprocess.run(
        [sys.executable, '-B', ROOT / 'vp/kalam_vp.py', 'run', firmware,
         '--preset', preset, '--simulator', simulator, *options],
        stdin=subprocess.DEVNULL, capture_output=True, timeout=30,
    )


def refusals(firmware, simulator):
    cases = [
        (('--interactive',), b'requires a terminal'),
        (('--interactive', '--gdb'), b'--interactive cannot be used with --gdb'),
        (('--press', 'missing-colon'), b'--press'),
        (('--press', '12:8'), b'--press'),
        (('--press', '18446744073709551616:0'), b'--press'),
    ]
    for options, diagnostic in cases:
        result = run(firmware, simulator, *options)
        assert result.returncode == 2 and diagnostic in result.stderr, (options, result.stderr)


def board_off(build, simulator):
    # Exact console bytes and final results captured from uninstrumented blink/counters.
    demos = (
        ('blink', b'', 8067, 8062),
        ('counters', b'C=000000000000000a\nI=000000000000000e\n', 350, 345),
    )
    for preset, title, unit in (('ut', 'untimed', 'steps'), ('lt', 'loosely timed', 'cycles')):
        components = ' '.join(f'{name}={preset}' for name in COMPONENTS)
        for demo, console, cycles, retired in demos:
            result = run(build / f'{demo}.elf', simulator, preset=preset)
            expected = (f'kalam-vp: PASS exit=0 preset={preset} ({title}) {unit}={cycles} '
                        f'instret={retired} components: {components}\n')
            assert result.returncode == 0 and result.stdout == console + expected.encode(), result


def pins_and_replay(firmware, simulator):
    def checked(*options):
        result = run(firmware, simulator, *options)
        assert result.returncode == 0, result.stderr
        return result.stdout

    plain = checked()
    output = checked('--pins')
    gpio = re.findall(rb'^kalam-vp: gpio cycle=([0-9]+) out=0x([0-9a-f]{2}) oe=0x([0-9a-f]{2})$',
                      output, re.MULTILINE)
    assert [int(out, 16) for _, out, _ in gpio] == [0, 1, 0, 1, 0, 1, 0, 1, 0], gpio
    assert all(oe == b'01' for _, _, oe in gpio), gpio
    assert output.splitlines()[-1] == plain.splitlines()[-1], output

    script = ('--press', '340:3', '--press', '200:7', '--press', '200:6',
              '--press', '375:0', '--press', '9000:2')
    first = checked('--pins', '--hold-cycles', '12', *script)
    second = checked('--pins', '--hold-cycles', '12', *script)
    assert first == second, (first, second)
    assert re.findall(rb'^kalam-vp: press cycle=([0-9]+) pin=([0-7])$', first, re.MULTILINE) == [
        (b'200', b'7'), (b'200', b'6'), (b'340', b'3'),
    ], first
    record = re.search(rb'^inputs=([0-9:,]*)$', first, re.MULTILINE)
    assert record and record[1] == b'200:7,200:6,340:3', first
    replay = tuple(part for press in record[1].decode().split(',') for part in ('--press', press))
    assert first == checked('--pins', '--hold-cycles', '12', *replay), first


def input_reaches_firmware(build, simulator):
    # Arm LED 0, then mirror input 6 to OUT in a four-instruction polling loop.
    # GPIO base and offsets follow the Spec's GPIO register table.
    words = (
        0x200002B7,  # lui t0, 0x20000
        0x00100313,  # li t1, 1
        0x0062A223,  # sw t1, 4(t0)
        0x0082A303,  # loop: lw t1, 8(t0)
        0x00635313,  # srli t1, t1, 6
        0x0062A023,  # sw t1, 0(t0)
        0xFF5FF06F,  # j loop
    )
    firmware = build / 'mirror_button.elf'
    firmware.write_bytes(elf([code(payload=struct.pack('<7I', *words))]))
    for preset in ('ut', 'lt'):
        result = run(firmware, simulator, '--pins', '--max-cycles', '100', '--hold-cycles', '16',
                     '--press', '32:6', preset=preset)
        assert result.returncode == 3, result
        gpio = re.findall(rb'^kalam-vp: gpio cycle=([0-9]+) out=0x([0-9a-f]{2}) oe=0x01$',
                          result.stdout, re.MULTILINE)
        assert [out for _, out in gpio] == [b'00', b'01', b'00'], result.stdout
        rise, fall = (int(cycle) for cycle, _ in gpio[1:])
        assert 32 <= rise < 40 and 48 <= fall < 56, (preset, gpio)


def interactive_result(firmware, simulator, *, pause):
    master, slave = pty.openpty()
    output = bytearray()
    with os.fdopen(master, 'rb', buffering=0) as terminal, os.fdopen(slave, 'rb') as tty:
        termios.tcsetwinsize(slave, (24, 100))
        with subprocess.Popen(
            [sys.executable, '-B', ROOT / 'vp/kalam_vp.py', 'run', firmware,
             '--preset', 'lt', '--simulator', simulator, '--interactive', '--speed', '0'],
            stdin=tty, stdout=tty, stderr=subprocess.STDOUT,
        ) as runner:
            tty.close()
            try:
                deadline = time.monotonic() + 30
                while select.select([terminal], [], [], max(0, deadline - time.monotonic()))[0]:
                    try:
                        data = terminal.read(4096)
                    except OSError as error:
                        if error.errno != errno.EIO:
                            raise
                        break  # Linux PTY after the last slave descriptor closes.
                    if not data:
                        break
                    output.extend(data)
                    if pause and b'cycle=0 ' in output:
                        runner.send_signal(signal.SIGSTOP)
                        time.sleep(3)
                        runner.send_signal(signal.SIGCONT)
                        pause = False
                    assert time.monotonic() < deadline, bytes(output[-1000:])
                else:
                    raise AssertionError(bytes(output[-1000:]))
                assert not pause, 'runner exited before it could be paused'
                return runner.wait(timeout=5), bytes(output).splitlines()[-1]
            finally:
                if runner.poll() is None:
                    runner.kill()


def paused_terminal_preserves_result(build, simulator):
    # Flood the live socket with GPIO changes and console bytes. The console
    # also fills the PTY if the test process is delayed before it sends SIGSTOP.
    words = (
        0x200002B7,  # lui t0, 0x20000 (GPIO base)
        0x00100313,  # li t1, 1
        0x0062A223,  # sw t1, 4(t0) (OE)
        0x200013B7,  # lui t2, 0x20001 (SIMCTL base + 256)
        0x00A00E13,  # li t3, 10 (newline)
        0x00008EB7,  # lui t4, 0x8 (32768 iterations)
        0x0062AA23,  # loop: sw t1, 20(t0) (OUT_TGL)
        0xF1C3A023,  # sw t3, -256(t2) (PUTC)
        0xFFFE8E93,  # addi t4, t4, -1
        0xFE0E9AE3,  # bnez t4, loop
        0xF003A223,  # sw zero, -252(t2) (EXIT 0)
    )
    firmware = build / 'pin_storm.elf'
    firmware.write_bytes(elf([code(payload=struct.pack(f'<{len(words)}I', *words))]))
    control = interactive_result(firmware, simulator, pause=False)
    assert control[0] == 0 and control[1].startswith(b'kalam-vp: PASS exit=0 '), control
    paused = interactive_result(firmware, simulator, pause=True)
    assert paused == control, (control, paused)
    print(f'Paused terminal preserved exit {paused[0]} and result {paused[1].decode()}', flush=True)


def screen(data, rows, columns):
    """The rows a terminal shows after data: printing, wrap, CR, LF, scrolling, save and restore, CUU, EL."""
    grid = [[' '] * columns for _ in range(rows)]
    row = column = 0
    saved = (0, 0)
    text = data.decode()

    def down():
        nonlocal row
        if row == rows - 1:
            grid.pop(0)
            grid.append([' '] * columns)
        else:
            row += 1
    i = 0
    while i < len(text):
        char = text[i]
        if char == '\x1b':
            if text[i + 1] in '78':
                if text[i + 1] == '7':
                    saved = (row, column)
                else:
                    row, column = saved
                i += 2
                continue
            sequence = re.match(r'\x1b\[([0-9;]*)([A-Za-z])', text[i:])
            if sequence[2] == 'A':
                row = max(0, row - int(sequence[1] or 1))
            elif sequence[2] == 'K':
                grid[row] = [' '] * columns
            i += sequence.end()
            continue
        if char == '\r':
            column = 0
        elif char == '\n':
            down()
        else:
            if column == columns:
                column = 0
                down()
            grid[row][column] = char
            column += 1
        i += 1
    return [''.join(line).rstrip() for line in grid]


def console_survives_scrolling():
    # Firmware prints one byte at a time, and the pins change between bytes,
    # after the screen has filled and every new line scrolls it.
    rows, columns = 6, 120
    master, slave = pty.openpty()
    termios.tcsetwinsize(slave, (rows, columns))
    with os.fdopen(master, 'rb', buffering=0) as terminal, os.fdopen(slave, 'wb', buffering=0) as tty:
        display = live_console.Display(tty, 25_000_000)
        display.oe = 0x1F
        captured = bytearray()

        def drain():
            while select.select([terminal], [], [], 0)[0]:
                captured.extend(terminal.read(4096))
        for n in range(8):
            display.show(f'line {n}\n'.encode())
            drain()
        for n, char in enumerate(b'count=3\ncount=4\nlong ' + b'x' * 150 + b'\ncou'):
            display.cycle, display.out = n, n & 0x1F
            display.show(bytes((char,)))
            drain()
            shown = screen(bytes(captured), rows, columns)
            assert 'cycle=' in shown[-1], shown
        display.show(b'nt=5\n')
        display.finish()
        drain()
    shown = screen(bytes(captured), rows, columns)
    assert shown == ['count=3', 'count=4', 'long ' + 'x' * 115, 'x' * 35, 'count=5', ''], shown
    print('Console text stays whole while the terminal scrolls', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--simulator', type=Path, required=True)
    parser.add_argument('--build', type=Path, required=True)
    args = parser.parse_args()
    console_survives_scrolling()
    subprocess.run([MAKE, '-C', ROOT / 'fw', f'BUILD={args.build}', 'DEMOS=blink counters'], check=True)
    board_off(args.build, args.simulator)
    firmware = args.build / 'blink.elf'
    refusals(firmware, args.simulator)
    pins_and_replay(firmware, args.simulator)
    input_reaches_firmware(args.build, args.simulator)
    paused_terminal_preserves_result(args.build, args.simulator)


if __name__ == '__main__':
    main()
