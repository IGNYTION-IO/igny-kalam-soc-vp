# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : live_console.py
# Created     : 2026-12-11
# Description : Terminal rendering and socket pump for interactive firmware runs.
# =============================================================================
from collections import deque
from contextlib import contextmanager
import locale
import os
import selectors
import signal
import socket
import subprocess
import sys
import tempfile
import termios
import time
import tty


@contextmanager
def terminal(input_fd):
    saved = termios.tcgetattr(input_fd)
    try:
        tty.setcbreak(input_fd)
        yield
    finally:
        termios.tcsetattr(input_fd, termios.TCSANOW, saved)


class Display:
    """Console text above one status line, redrawn by relative moves only.

    The console line still open is kept and rewritten from its start, so the
    display stays intact when the terminal scrolls.
    """
    LIT = {'on': '\x1b[1;38;5;214m\u25cf\x1b[0m', 'off': '\x1b[2m\u25cb\x1b[0m', 'in': '\x1b[36m\u25a1\x1b[0m'}
    PLAIN = {'on': '*', 'off': '.', 'in': '_'}

    def __init__(self, output, clock_hz):
        self.output = output
        self.clock_hz = clock_hz
        self.rendered = False
        self.line = b''
        self.rows = 0
        self.cycle = 0
        self.out = 0
        self.oe = 0
        self.applied = []
        self.glyphs = self.LIT if locale.getpreferredencoding(False).lower().replace('-', '') == 'utf8' \
            else self.PLAIN

    def width(self):
        return os.get_terminal_size(self.output.fileno()).columns

    def clear(self):
        if self.rendered:
            self.output.write(b'\r\x1b[2K' + b'\x1b[1A\x1b[2K' * self.rows + b'\r')
            self.rendered = False

    def show(self, console):
        self.clear()
        width = self.width()
        text = self.line + console
        self.output.write(text)
        self.line = text.rpartition(b'\n')[2]
        self.rows = -(-len(self.line) // width) if self.line else 0
        if self.line:
            self.output.write(b'\n')
        states = ['in' if not self.oe & (1 << n) else 'on' if self.out & (1 << n) else 'off'
                  for n in range(8)]
        board = ' '.join(f'{n}{self.glyphs[state]}' for n, state in enumerate(states))
        pins = ' '.join(f'{n}:{state}' for n, state in enumerate(states))
        time_s = f't={self.cycle / self.clock_hz:.6f}s'
        status = f'cycle={self.cycle} {pins} {time_s}'
        room = width - 1 - (len(states) * 3 + 1)
        if room >= len(status):
            self.output.write(f'{board}  {status}'.encode())
        elif room >= len(f'cycle={self.cycle} {time_s}'):
            self.output.write(f'{board}  cycle={self.cycle} {time_s}'.encode())
        else:
            self.output.write(status[:max(0, width - 1)].encode('ascii'))
        self.output.flush()
        self.rendered = True

    def finish(self):
        self.clear()
        if self.line:
            self.output.write(self.line + b'\n')
            self.line, self.rows = b'', 0
        self.output.flush()


def receive(channel, display):
    """Drain one batch, checking packet boundaries before interpreting bytes."""
    console = bytearray()
    changed, closed = False, False
    for _ in range(256):
        try:
            packet = channel.recv(12)
        except BlockingIOError:
            break
        if not packet:
            closed = True
            break
        tag = packet[:1]
        if tag == b'C' and len(packet) == 2:
            console.append(packet[1])
        elif tag == b'G' and len(packet) == 11:
            display.cycle = int.from_bytes(packet[1:9], 'big')
            display.out, display.oe = packet[9:]
            changed = True
        elif tag == b'S' and len(packet) == 9:
            display.cycle = int.from_bytes(packet[1:], 'big')
            changed = True
        elif tag == b'P' and len(packet) == 10 and packet[9] < 8:
            cycle = int.from_bytes(packet[1:9], 'big')
            display.applied.append(f'{cycle}:{packet[9]}')
        else:
            raise ValueError('the simulator sent an invalid live packet')
    if changed or console:
        display.show(console)
    return closed


def pump(child, channel, display, input_fd, received_signal, grace):
    pending = deque()
    quitting, ended = None, None
    display.show(b'')
    with selectors.DefaultSelector() as selector:
        selector.register(channel, selectors.EVENT_READ)
        selector.register(input_fd, selectors.EVENT_READ)
        while True:
            now = time.monotonic()
            if child.poll() is not None and ended is None:
                ended = now
            if ended is not None and now >= ended + grace:
                raise ValueError('the live socket did not close after the simulator exited')
            if quitting is not None and now >= quitting + grace:
                raise ValueError('the simulator did not acknowledge the stop request')
            if received_signal() == signal.SIGTERM:
                raise InterruptedError('the run was cancelled')
            if received_signal() == signal.SIGINT and quitting is None:
                pending.append(b'Q')
                quitting = now
            if quitting is not None and input_fd in selector.get_map():
                selector.unregister(input_fd)

            selector.modify(channel, selectors.EVENT_READ | (selectors.EVENT_WRITE if pending else 0))
            for key, mask in selector.select(timeout=0.05):
                if key.fileobj == channel:
                    if mask & selectors.EVENT_READ and receive(channel, display):
                        child.wait(timeout=grace)
                        return
                    if mask & selectors.EVENT_WRITE:
                        while pending:
                            try:
                                channel.sendall(pending[0])
                            except BlockingIOError:
                                break
                            except BrokenPipeError:
                                pending.clear()
                                break
                            pending.popleft()
                else:
                    keys = os.read(input_fd, 128)
                    if not keys:
                        raise ValueError('terminal input disconnected')
                    for value in keys:
                        if value in b'q\x03':
                            pending.append(b'Q')
                            quitting = now
                            break
                        if value in b'01234567':
                            pending.append(bytes((ord('B'), value - ord('0'))))
                    if len(pending) > 4096:
                        raise ValueError('too many pending button presses')


def run(command, env, stop, stop_with_runner, grace, clock_hz):
    """Run a live simulator in its own process group and restore the terminal on every path."""
    child = None
    previous = {sig: signal.getsignal(sig) for sig in (signal.SIGINT, signal.SIGTERM)}
    caught = None

    def interrupt(number, _frame):
        nonlocal caught
        if caught != signal.SIGTERM:
            caught = number

    try:
        for sig, handler in previous.items():
            if handler != signal.SIG_IGN:
                signal.signal(sig, interrupt)
        parent, peer = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        with parent, peer, tempfile.TemporaryFile() as stdout, tempfile.TemporaryFile() as stderr:
            parent.setblocking(False)
            input_fd = sys.stdin.fileno()
            display = Display(sys.stdout.buffer, clock_hz)
            command = [*map(str, command), '--live-fd', str(peer.fileno())]
            child = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr,
                                     env=env, pass_fds=(peer.fileno(),), start_new_session=True,
                                     preexec_fn=stop_with_runner)
            peer.close()
            try:
                with terminal(input_fd):
                    pump(child, parent, display, input_fd, lambda: caught, grace)
            finally:
                display.finish()
            stdout.seek(0)
            stderr.seek(0)
            process = subprocess.CompletedProcess(command, child.returncode, stdout.read(), stderr.read())
            return process, ','.join(display.applied)
    finally:
        try:
            if child is not None:
                stop(child)
        finally:
            for sig, handler in previous.items():
                signal.signal(sig, handler)
