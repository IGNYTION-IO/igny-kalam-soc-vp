#!/usr/bin/env python3
# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : kalam_vp.py
# Created     : 2026-12-02
# Description : Command-line runner: load a firmware ELF into the virtual prototype and run it.
# =============================================================================
"""Run Kalam-SoC firmware on the virtual prototype.

    kalam_vp.py run <firmware.elf> --preset ut|lt [--set views.<block>=model|rtl|shadow]...
                    [--max-cycles N] [--build DIR | --simulator PATH] [--verbose]
                    [--gdb [--gdb-port N]] [--interactive] [--pins] [--press CYCLE:PIN]...
                    [--hold-cycles N] [--speed N]

The runner checks the ELF against the memory map, loads it into instruction memory through the
backdoor, runs it until the firmware writes EXIT (Spec v1.2.1 SIM-01), prints what the firmware
wrote to PUTC, and ends with one result line naming the preset and each component's level.

--set views.<block>=... chooses the view of a core block (alu, alu_adder, br_cmp or imm_gen), with
the keys and values of DKSF's kalam.toml: model (the C++ model, the default), rtl (the Verilated
RTL the build was configured with) or shadow (both on the same inputs; the core uses the RTL, and
the run stops at the first output where they differ).

--gdb starts the simulator's GDB server on 127.0.0.1 and prints one line on stderr,
GDB_ENDPOINT 127.0.0.1:<port>, when a debugger can connect (target remote 127.0.0.1:<port>). The
run waits there, before the first instruction, until a debugger connects. --gdb-port N asks for
port N; the default, 0, lets the system choose. The console output, the result line and the exit
code are those of the same run without a debugger.

Exit codes:
    0  the firmware wrote EXIT with the value 0
    1  the firmware wrote EXIT with another value (printed in the result line)
    2  refused before the run: bad arguments, unknown preset, an ELF that cannot run here, or a
       configuration the platform does not admit
    3  the cycle budget ran out before EXIT
    4  the simulator failed: it could not be found or built, or the model stopped with an error
    5  shadow mismatch: a block's RTL and model gave different outputs (printed in the result line)
    6  the CPU halted before EXIT: ECALL, EBREAK, an illegal instruction or a misaligned access
       (CORE-09 to CORE-11; the cause and pc are printed in the result line)
    7  the user stopped an interactive run with q or Ctrl-C
A debugger's kill, and a non-interactive run cancelled with Ctrl-C, end with code 4.
"""
import argparse
import ctypes
import errno
from pathlib import Path
import json
import os
import re
import selectors
import signal
import stat
import subprocess
import sys
import tempfile
from termios import error as termios_error
import time
import tomllib

sys.path.insert(0, str(Path(__file__).resolve().parent))
import elf_image  # noqa: E402
import live_console  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CONFIGS = ROOT / 'configs'
REGMAP = ROOT / 'spec' / 'regmap.yaml'
SIMULATOR_TARGET = 'kalam-vp-sim'
DEFAULT_BUILD = ROOT.parent / f'{ROOT.name}-build'
DEFAULT_MAX_CYCLES = 1_000_000
DEFAULT_HOLD_CYCLES = 20_000
DEFAULT_INTERACTIVE_SPEED = 100_000
MAX_U64 = 2**64 - 1
KALAM_CLOCK_HZ = 25_000_000

SUCCESS, FIRMWARE_FAILED, REFUSED, BUDGET, SIMULATOR_FAILED, SHADOW, HALTED, STOPPED = range(8)
SIMULATOR_REFUSED = 3  # kalam-vp-sim: the platform did not admit the configuration or the image
SIMULATOR_RUN_FAILED = 4  # kalam-vp-sim: the run itself went wrong
PRESET_NAME = re.compile(r'[a-z][a-z0-9-]*')
RUNGS = ('ut', 'lt')
RUNG_NAMES = {'ut': 'untimed', 'lt': 'loosely timed'}
# Core blocks with a selectable view, and the CCI parameter each kalam.toml key maps to.
VIEW_BLOCKS = ('alu', 'alu_adder', 'br_cmp', 'imm_gen')
VIEWS = ('model', 'rtl', 'shadow')
VIEW_PARAMETER = 'soc.cpu0.core.{}.view'
# Why the CPU halted (CORE-09 to CORE-11), as the platform names it.
HALT_CAUSES = ('ecall', 'ebreak', 'illegal', 'misaligned_load', 'misaligned_store', 'misaligned_target')
# A number as the simulator writes it: ASCII decimal digits only (str.isdigit() also takes '²').
DECIMAL = re.compile(r'[0-9]+')
# The GDB server's CCI parameters (debug/INTERFACES.md section 5). With them, the simulator writes
# where a debugger connects to its endpoint file (--endpoint) once, when its server listens at the
# attach stop: one line, loopback only, the port it actually bound. It writes the file whole under
# a temporary name and renames it, so the file is either absent or complete.
DEBUG_PARAMETER = 'soc.debug0.{}'
ENDPOINT_FILE = re.compile(rb'127\.0\.0\.1:([1-9][0-9]{0,4})\n')
ENDPOINT_FILE_LONGEST = len(b'127.0.0.1:65535\n')
# The runner's own endpoint line is the only line it prints that holds GDB_ENDPOINT: under --gdb,
# what it shows of the simulator's messages and result has the token written GDB-ENDPOINT.
ENDPOINT_TOKEN, SHOWN_TOKEN = 'GDB_ENDPOINT', 'GDB-ENDPOINT'
# How long after its start the simulator has to write its endpoint file. It reaches the attach stop
# about a second after it starts; one still running without the file after this long is waiting where
# no debugger can find it.
READY_SECONDS = 20
# How long the simulator's process group has to end after SIGTERM, and then after SIGKILL; and how
# long its output is still read once the simulator itself has ended.
STOP_GRACE_SECONDS = 5
# The signals that cancel a run with a debugger: Ctrl-C in the runner's terminal, and SIGTERM.
CANCELLING = (signal.SIGINT, signal.SIGTERM)
# A shadow mismatch is a failure whose whole detail is the platform's code, then the block and
# port, both values, the cycle and the pc. The code anywhere else (a file path, another message)
# is not a mismatch.
SHADOW_MISMATCH = re.compile(r'SHADOW_MISMATCH ((?:' + '|'.join(VIEW_BLOCKS) + r')\.\w+ '
                             r'rtl=0x[0-9a-fA-F]+ model=0x[0-9a-fA-F]+ at cycle \d+, pc=0x[0-9a-fA-F]+)')


class Refused(Exception):
    """Input refused before the run (exit code 2)."""


class SimulatorFailed(Exception):
    """The simulator could not run or reported an error (exit code 4)."""


class Cancelled(Exception):
    """The run was interrupted (Ctrl-C) or terminated (SIGTERM) while the simulator ran (exit code 4)."""


def group_alive(group):
    """True while any process of the process group is left, zombies included."""
    try:
        os.killpg(group, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def signal_group(child, sig):
    """Signal the simulator's process group, and the simulator itself in case it has left the group."""
    try:
        os.killpg(child.pid, sig)
    except ProcessLookupError:
        pass
    child.send_signal(sig)  # nothing once the simulator has been reaped


def stop(child):
    """End the simulator's whole process group and reap the simulator: SIGTERM, then SIGKILL to what
    is left after the grace period. Done only when no process of the group is left, so a helper that
    ignores SIGTERM does not outlive a simulator that ended at once."""
    for sig in (signal.SIGTERM, signal.SIGKILL):
        signal_group(child, sig)
        deadline = time.monotonic() + STOP_GRACE_SECONDS
        while time.monotonic() < deadline:
            child.poll()  # reaps the simulator, so it is not counted once it has ended
            if child.returncode is not None and not group_alive(child.pid):
                return
            time.sleep(0.02)


def stop_with_runner(runner=os.getpid()):
    """In the simulator, before it starts: Linux sends it SIGTERM when the runner ends, even if the
    runner is killed and cannot stop it (PR_SET_PDEATHSIG). A runner already gone ends it at once."""
    ctypes.CDLL(None, use_errno=True).prctl(1, signal.SIGTERM, 0, 0, 0)  # 1: PR_SET_PDEATHSIG
    if os.getppid() != runner:
        os._exit(1)


def read_output(child, watch):
    """Collect the simulator's stdout and stderr as they come, and call watch(running) about every
    0.1 s while the simulator runs and once when it has ended; watch() may raise to end the run.
    Returns stdout and stderr. Reading goes on as long as the simulator runs, even with both closed,
    and ends when both are closed or STOP_GRACE_SECONDS after the simulator itself has ended:
    something it left in its process group may hold them open."""
    output = {child.stdout.fileno(): bytearray(), child.stderr.fileno(): bytearray()}
    ended = None
    with selectors.DefaultSelector() as selector:
        for descriptor in output:
            selector.register(descriptor, selectors.EVENT_READ)
        while ended is None or (selector.get_map() and time.monotonic() < ended + STOP_GRACE_SECONDS):
            if selector.get_map():
                for key, _ in selector.select(timeout=0.1):
                    data = os.read(key.fd, 65536)
                    if data:
                        output[key.fd] += data
                    else:
                        selector.unregister(key.fd)
            else:
                time.sleep(0.1)
            if ended is None:
                running = child.poll() is None
                watch(running)
                if not running:
                    ended = time.monotonic()
    return bytes(output[child.stdout.fileno()]), bytes(output[child.stderr.fileno()])


def attached(command, env, port, endpoint_file):
    """Run the simulator with its GDB server, and print its endpoint as soon as it has one.

    The simulator writes the endpoint to endpoint_file (--endpoint) when a debugger can connect. The
    runner reads the file whole while the simulator runs and prints GDB_ENDPOINT 127.0.0.1:<port> on
    stderr, once. A file that is not one line 127.0.0.1:<port>, with the port asked for if one was,
    is the simulator's error; so is no file READY_SECONDS after the start while the simulator runs, or
    at its end. Its stdout and stderr are never read for the endpoint: they are kept as without --gdb,
    and run() shows them, like the result, with ENDPOINT_TOKEN written as SHOWN_TOKEN.
    Returns a CompletedProcess like start() does.

    The simulator runs in its own session, so a Ctrl-C in this terminal reaches only the runner,
    which stops the simulator's whole process group. From the first Ctrl-C or SIGTERM on, further
    ones are ignored until that is done."""
    previous = {sig: signal.getsignal(sig) for sig in CANCELLING}

    def ignore_cancelling():
        for sig in CANCELLING:
            signal.signal(sig, signal.SIG_IGN)

    def cancel(signum, frame):
        ignore_cancelling()
        raise Cancelled()

    started, endpoint = None, None

    def watch(running):
        nonlocal endpoint
        if endpoint is not None:
            return
        try:
            # Without blocking and without following a link: only a regular file is read, whole.
            descriptor = os.open(endpoint_file, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
        except FileNotFoundError:
            if running and time.monotonic() > started + READY_SECONDS:
                raise SimulatorFailed(f'the simulator did not report a debugger endpoint within {READY_SECONDS} s'
                                      ) from None
            return
        except OSError as error:
            if error.errno == errno.ELOOP:
                raise SimulatorFailed('the debugger endpoint file is a symbolic link, not a regular file') from None
            raise SimulatorFailed(f'cannot read the debugger endpoint file: {error.strerror or error}') from None
        try:
            info = os.fstat(descriptor)
            if not stat.S_ISREG(info.st_mode):
                raise SimulatorFailed('the debugger endpoint file is not a regular file')
            data = os.read(descriptor, ENDPOINT_FILE_LONGEST + 1)
        except OSError as error:
            raise SimulatorFailed(f'cannot read the debugger endpoint file: {error.strerror or error}') from None
        finally:
            os.close(descriptor)
        match = ENDPOINT_FILE.fullmatch(data) if len(data) == info.st_size else None
        if not match:
            raise SimulatorFailed('the simulator wrote a malformed debugger endpoint file, not one line '
                                  '127.0.0.1:<port>')
        number = int(match[1])
        if number > 65535 or (port and number != port):
            why = 'not a port number' if number > 65535 else f'not the port {port} asked for'
            raise SimulatorFailed(f'the simulator reported the debugger endpoint 127.0.0.1:{number}, {why}')
        endpoint = number
        sys.stderr.write(f'GDB_ENDPOINT 127.0.0.1:{number}\n')
        sys.stderr.flush()

    child = None
    try:
        for sig, handler in previous.items():
            if handler != signal.SIG_IGN:  # a runner started with Ctrl-C ignored keeps ignoring it
                signal.signal(sig, cancel)
        try:
            child = subprocess.Popen([str(part) for part in command], stdin=subprocess.DEVNULL,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env,
                                     start_new_session=True, preexec_fn=stop_with_runner)
        except OSError as error:
            raise SimulatorFailed(f'cannot start the simulator {command[0]}: {error.strerror or error}') from None
        started = time.monotonic()
        stdout, stderr = read_output(child, watch)
        child.wait()
    finally:
        # Whatever ends this function, nothing the simulator started outlives it. From here on a
        # Ctrl-C or SIGTERM is ignored; one that arrives before that takes effect still leaves the
        # stop below to run.
        try:
            ignore_cancelling()
        finally:
            try:
                if child is not None:
                    stop(child)
                    child.stdout.close()
                    child.stderr.close()
            finally:
                for sig, handler in previous.items():
                    signal.signal(sig, handler)
    if endpoint is None and child.returncode == 0:
        raise SimulatorFailed('the simulator finished without reporting a debugger endpoint')
    return subprocess.CompletedProcess(command, child.returncode, stdout, stderr)


def start(command, what, **options):
    """Run a program; a program that cannot be started is a simulator failure, not a firmware one."""
    try:
        return subprocess.run([str(part) for part in command], **options)
    except OSError as error:
        raise SimulatorFailed(f'cannot start {what} {command[0]}: {error.strerror or error}') from None


def memory_map():
    """IMEM and DMEM regions at their Spec v1.2.1 default sizes, from the register source."""
    memories = {m['name']: m for m in json.loads(REGMAP.read_text())['memories']}
    return (elf_image.Region('IMEM', memories['imem']['base'], memories['imem']['default_bytes']),
            elf_image.Region('DMEM', memories['dmem']['base'], memories['dmem']['default_bytes']))


def available_presets():
    return sorted(p.stem for p in CONFIGS.glob('*.toml') if PRESET_NAME.fullmatch(p.stem))


def load_preset(name):
    """Return (rung, quantum_cycles or None) for the preset `name`."""
    if not PRESET_NAME.fullmatch(name) or not (CONFIGS / f'{name}.toml').is_file():
        raise Refused(f'unknown preset {name!r}; available: {", ".join(available_presets()) or "none"}')
    path = CONFIGS / f'{name}.toml'
    try:
        data = tomllib.loads(path.read_text())
    except (tomllib.TOMLDecodeError, UnicodeDecodeError) as error:
        raise Refused(f'preset {name}: {path} is not valid TOML: {error}') from None
    unknown = set(data) - {'rung', 'soc'}
    soc = data.get('soc', {})
    if isinstance(soc, dict):
        unknown |= {f'soc.{key}' for key in soc if key != 'quantum_cycles'}
    else:
        unknown.add('soc')
    if unknown:
        raise Refused(f'preset {name}: unknown setting(s) {", ".join(sorted(unknown))}')
    rung = data.get('rung')
    if rung not in RUNGS:
        raise Refused(f'preset {name}: rung must be one of {", ".join(RUNGS)}, not {rung!r}')
    quantum = soc.get('quantum_cycles')
    if quantum is not None and (type(quantum) is not int or quantum != 1):
        raise Refused(f'preset {name}: soc.quantum_cycles must be 1 (the only quantum this runner supports), '
                      f'not {quantum!r}')
    return rung, quantum


def chosen_views(sets):
    """Return {block: view} for the --set options, or raise Refused naming every bad one."""
    views, reasons = {}, []
    for text in sets:
        key, sep, value = text.partition('=')
        key, value = key.strip(), value.strip()
        # As in TOML: the view bare, or inside one matching pair of quotes.
        if len(value) >= 2 and value[0] == value[-1] and value[0] in '"\'':
            value = value[1:-1]
        section, _, block = key.partition('.')
        if not sep or section != 'views' or not block:
            reasons.append(f'--set {text}: write --set views.<block>=<view>; the runner takes only view '
                           f'settings ({", ".join("views." + b for b in VIEW_BLOCKS)})')
        elif block not in VIEW_BLOCKS:
            reasons.append(f'--set {text}: {block} has no selectable view in this simulator; '
                           f'the blocks with one are {", ".join(VIEW_BLOCKS)}')
        elif value not in VIEWS:
            reasons.append(f'--set {text}: the view must be one of {", ".join(VIEWS)}, not {value!r}')
        elif block in views:
            reasons.append(f'--set views.{block} is given twice')
        else:
            views[block] = value
    if reasons:
        raise Refused('\n'.join(reasons))
    return views


def find_simulator(args):
    """Return the simulator path, building it in the selected build directory if needed."""
    if args.simulator is not None:
        if not (args.simulator.is_file() and os.access(args.simulator, os.X_OK)):
            raise SimulatorFailed(f'simulator {args.simulator} is not an executable file')
        # The file just checked is the one that runs: never a same-named program found on PATH.
        return args.simulator.resolve()
    build = args.build.resolve()
    cache = build / 'CMakeCache.txt'
    if not cache.is_file():
        raise SimulatorFailed(f'{build} is not a configured build directory; configure and build the '
                              'project as docs/GETTING_STARTED.md says, or pass --build DIR')
    cmake = None
    for line in cache.read_text(errors='replace').splitlines():
        if line.startswith('CMAKE_COMMAND:'):
            cmake = line.split('=', 1)[1]
    if not cmake:
        raise SimulatorFailed(f'{cache} does not name the CMake that configured it')
    # Always ask CMake: it rebuilds a stale simulator and does nothing for a current one.
    result = start([cmake, '--build', build, '--target', SIMULATOR_TARGET], 'CMake', text=True,
                   capture_output=True)
    if result.returncode != 0:
        tail = '\n'.join((result.stdout + result.stderr).splitlines()[-20:])
        raise SimulatorFailed(f'building {SIMULATOR_TARGET} in {build} failed (if the target is unknown, '
                              f'configure the build again):\n{tail}')
    simulator = build / 'vp' / SIMULATOR_TARGET
    if not simulator.is_file():
        raise SimulatorFailed(f'the build finished but {simulator} does not exist')
    return simulator


def unsigned(result, key, bits):
    """The simulator's unsigned number `key`, within its native width, or SimulatorFailed.

    The digit count is bounded before conversion, so int() never sees more digits than the width
    allows and cannot fail (Python refuses decimal strings over 4,300 digits)."""
    text = result.get(key)
    if (text is None or not DECIMAL.fullmatch(text) or len(text) > len(str(2 ** bits - 1))
            or int(text) >= 2 ** bits):
        shown = 'nothing' if text is None else repr(text[:24]) + (f'… ({len(text)} characters)' if len(text) > 24 else '')
        raise SimulatorFailed(f'the simulator reported {key} as {shown}, not an unsigned {bits}-bit decimal number')
    return int(text)


def parse_result(text):
    result, rungs, views = {}, {}, {}
    for line in text.splitlines():
        key, sep, value = line.partition('=')
        if not sep:
            raise SimulatorFailed(f'malformed simulator result line {line!r}')
        if key.startswith('rung.'):
            rungs[key[len('rung.'):]] = value
        elif key.startswith('view.'):
            views[key[len('view.'):]] = value
        else:
            result[key] = value
    if result.get('completion') not in ('exited', 'budget', 'failed', 'halted', 'stopped'):
        raise SimulatorFailed(f'the simulator reported no completion: {text!r}')
    return result, rungs, views


def run(args):
    if args.interactive and args.gdb:
        raise Refused('--interactive cannot be used with --gdb')
    if args.interactive and not (sys.stdin.isatty() and sys.stdout.isatty()):
        raise Refused('--interactive requires a terminal on stdin and stdout')
    for cycle, pin in args.press:
        if cycle > MAX_U64 - args.hold_cycles:
            raise Refused(f'--press {cycle}:{pin} plus --hold-cycles is out of range')
    if not args.gdb and args.gdb_port is not None:
        raise Refused('--gdb-port needs --gdb')
    rung, quantum = load_preset(args.preset)
    views = chosen_views(args.set)
    imem, dmem = memory_map()
    try:
        data = args.firmware.read_bytes()
    except OSError as error:
        raise Refused(f'cannot read {args.firmware}: {error.strerror}') from None
    try:
        image = elf_image.load(data, imem, dmem)
    except elf_image.ImageRefused as error:
        raise Refused(f'{args.firmware}: {error}') from None
    simulator = find_simulator(args)
    budget = args.max_cycles if args.max_cycles is not None else (
        MAX_U64 if args.interactive else DEFAULT_MAX_CYCLES)
    speed = args.speed if args.speed is not None else (
        DEFAULT_INTERACTIVE_SPEED if args.interactive else 0)
    board = args.interactive or args.pins or bool(args.press)

    with tempfile.TemporaryDirectory(prefix='kalam-vp-run-') as scratch:
        scratch = Path(scratch)
        (scratch / 'image.txt').write_text(''.join(f'{a:08x} {v:08x}\n' for a, v in image.words))
        command = [str(simulator), '--rung', rung, '--budget', str(budget),
                   '--image', str(scratch / 'image.txt'), '--console', str(scratch / 'console.bin'),
                   '--result', str(scratch / 'result.txt')]
        if quantum is not None:
            command += ['--quantum', str(quantum)]
        for block, view in sorted(views.items()):
            command += ['--set', VIEW_PARAMETER.format(block), json.dumps(view)]
        events = scratch / 'board.txt'
        if args.pins:
            command += ['--board-events', str(events)]
        if board:
            command += ['--set', 'board0.hold_cycles', str(args.hold_cycles)]
        for cycle, pin in args.press:
            command += ['--press', f'{cycle}:{pin}']
        if speed:
            command += ['--speed', str(speed)]
        env = dict(os.environ, SYSTEMC_DISABLE_COPYRIGHT_MESSAGE='1')
        if args.interactive:
            try:
                process, live_inputs = live_console.run(command, env, stop, stop_with_runner,
                                                       STOP_GRACE_SECONDS, KALAM_CLOCK_HZ)
            except (OSError, ValueError, termios_error, subprocess.SubprocessError) as error:
                raise SimulatorFailed(f'live console: {error}') from None
        elif args.gdb:
            port = args.gdb_port or 0
            command += ['--endpoint', str(scratch / 'endpoint.txt'),
                        '--set', DEBUG_PARAMETER.format('enabled'), 'true',
                        '--set', DEBUG_PARAMETER.format('port'), str(port),
                        '--set', DEBUG_PARAMETER.format('wait_for_client'), 'true']
            process = attached(command, env, port, scratch / 'endpoint.txt')
        else:
            process = start(command, 'the simulator', capture_output=True, env=env)
        if not args.interactive:
            console = (scratch / 'console.bin').read_bytes() if (scratch / 'console.bin').exists() else b''
            sys.stdout.buffer.write(console)
            if console and not console.endswith(b'\n'):
                sys.stdout.buffer.write(b'\n')
            sys.stdout.flush()
        log = (process.stdout + process.stderr).decode(errors='replace').strip()
        if args.gdb:
            log = log.replace(ENDPOINT_TOKEN, SHOWN_TOKEN)
        if process.returncode == SIMULATOR_REFUSED:
            reasons = [line.split('refused: ', 1)[1] for line in log.splitlines()
                       if line.startswith('kalam-vp-sim: refused: ')]
            if reasons:
                hint = ''
                if any(v != 'model' for v in views.values()) and '.view' in reasons[-1]:
                    hint = ('\n(an rtl or shadow view needs the block in the build: configure it with '
                            '-DKALAM_RTL_SRC_<block>=<your .sv files>; see docs/CORE_BLOCKS.md)')
                elif args.gdb and 'unconsumed platform preset: soc.debug0.' in reasons[-1]:
                    hint = '\n(this simulator was built without the GDB server)'
                raise Refused('the platform did not admit the configuration: '
                              + re.sub(r'^Error: | In file: .*', '', reasons[-1]) + hint)
        failed = [line.split('failed: ', 1)[1] for line in log.splitlines()
                  if line.startswith('kalam-vp-sim: failed: ')]
        if args.gdb and process.returncode == SIMULATOR_RUN_FAILED and failed:
            # The run's own failure, a debugger's kill among them: its reason, the rest with --verbose.
            raise SimulatorFailed(failed[-1] + (f'\n{log}' if args.verbose else ''))
        if process.returncode != 0 or not (scratch / 'result.txt').exists():
            raise SimulatorFailed(f'the simulator stopped with status {process.returncode}'
                                  + (f':\n{log}' if log else ''))
        if args.verbose and log:
            print(log, file=sys.stderr)
        report = (scratch / 'result.txt').read_text()
        result, rungs, used = parse_result(report.replace(ENDPOINT_TOKEN, SHOWN_TOKEN) if args.gdb else report)
        inputs = result.get('inputs')
        if board and (inputs is None or not valid_inputs(inputs, args.hold_cycles)):
            raise SimulatorFailed('the simulator did not report a valid inputs list')
        if args.interactive and live_inputs != inputs:
            raise SimulatorFailed('the live button presses differ from the reported inputs')
        if result['completion'] == 'stopped' and not args.interactive:
            raise SimulatorFailed('the simulator reported a user stop outside an interactive run')
        if args.pins:
            try:
                sys.stdout.buffer.write(events.read_bytes())
            except OSError as error:
                raise SimulatorFailed(f'cannot read the board events: {error}') from None
            sys.stdout.flush()

    # The platform must run the views asked for; a block it does not report ran as its model.
    wrong = {b: used.get(b, 'model') for b, v in views.items() if used.get(b, 'model') != v}
    if wrong:
        raise SimulatorFailed('the platform did not use the views asked for: '
                              + ', '.join(f'{b} ran as {v}, not {views[b]}' for b, v in sorted(wrong.items())))

    levels = ' '.join(f'{name}={level}' for name, level in sorted(rungs.items())) or 'none reported'
    # UT has no clock: its count is of logical steps, not clock cycles.
    counts = (f'{"steps" if rung == "ut" else "cycles"}={result.get("cycles", "?")} '
              f'instret={result.get("instret", "?")}')
    where = f'preset={args.preset} ({RUNG_NAMES[rung]}) {counts} components: {levels}'
    shown = {**{b: v for b, v in used.items() if v != 'model'}, **views}
    if shown:
        where += ' views: ' + ' '.join(f'{b}={v}' for b, v in sorted(shown.items()))
    completion = result['completion']
    if board:
        print(f'inputs={inputs}')
    if completion == 'stopped':
        cycle = unsigned(result, 'cycles', 64)
        print(f'kalam-vp: STOPPED by the user at cycle {cycle}', flush=True)
        return STOPPED
    if completion == 'exited':
        value = unsigned(result, 'exit_value', 64)
        if value == 0:
            print(f'kalam-vp: PASS exit=0 {where}', flush=True)
            return SUCCESS
        print(f'kalam-vp: FAIL exit={value} {where}', flush=True)
        return FIRMWARE_FAILED
    if completion == 'budget':
        print(f'kalam-vp: BUDGET no EXIT within --max-cycles {budget} {where}', flush=True)
        return BUDGET
    if completion == 'halted':
        # Every field of the HALT line is required; one the runner cannot read is the simulator's error.
        cause = result.get('halt_cause')
        if cause not in HALT_CAUSES:
            raise SimulatorFailed(f'the simulator reported a CPU halt with an unknown cause {cause!r}')
        pc, instret = unsigned(result, 'halt_pc', 32), unsigned(result, 'instret', 64)
        print(f'kalam-vp: HALT cause={cause} pc=0x{pc:08x} instret={instret} {where}', flush=True)
        return HALTED
    detail = result.get('detail', '')
    mismatch = SHADOW_MISMATCH.fullmatch(detail)
    if mismatch:
        print(f'kalam-vp: SHADOW {mismatch[1]} {where}', flush=True)
        return SHADOW
    print(f'kalam-vp: ERROR {detail or "the model stopped with an error"} {where}', flush=True)
    return SIMULATOR_FAILED


def positive(text):
    try:
        value = int(text, 0)
    except ValueError:
        raise argparse.ArgumentTypeError(f'{text!r} is not an integer') from None
    if not 0 < value < 2 ** 63:
        raise argparse.ArgumentTypeError('must be a positive integer')
    return value


def decimal_u64(text):
    if not re.fullmatch(r'[0-9]{1,20}', text) or int(text) > MAX_U64:
        raise argparse.ArgumentTypeError('must be an unsigned 64-bit decimal integer')
    return int(text)


def hold_cycles(text):
    value = decimal_u64(text)
    if not value:
        raise argparse.ArgumentTypeError('must be at least one cycle')
    return value


def button_press(text):
    cycle, _, pin = text.partition(':')
    if not re.fullmatch(r'[0-7]', pin):
        raise argparse.ArgumentTypeError('use CYCLE:PIN with PIN from 0 to 7')
    return decimal_u64(cycle), int(pin)


def valid_inputs(text, hold):
    if not text:
        return True
    previous = 0
    for entry in text.split(','):
        try:
            cycle, _ = button_press(entry)
        except argparse.ArgumentTypeError:
            return False
        if not previous <= cycle <= MAX_U64 - hold:
            return False
        previous = cycle
    return True


def port_number(text):
    if not DECIMAL.fullmatch(text) or len(text) > 5 or int(text) > 65535:
        raise argparse.ArgumentTypeError(f'{text!r} is not a port number from 0 to 65535')
    return int(text)


def main(argv=None):
    parser = argparse.ArgumentParser(prog='kalam_vp.py', description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    p = commands.add_parser('run', help='run a firmware ELF to EXIT')
    p.add_argument('firmware', type=Path, help='firmware ELF, for example a build of fw/demos/blink.c')
    p.add_argument('--preset', required=True, help='simulation preset in configs/: ut or lt')
    p.add_argument('--set', action='append', default=[], metavar='views.BLOCK=VIEW',
                   help=f'view of a core block ({", ".join(VIEW_BLOCKS)}): {" | ".join(VIEWS)}; repeatable')
    p.add_argument('--max-cycles', type=positive, metavar='N',
                   help=f'stop after N cycles without EXIT (default {DEFAULT_MAX_CYCLES}, unlimited interactively)')
    where = p.add_mutually_exclusive_group()
    where.add_argument('--build', type=Path, default=DEFAULT_BUILD,
                       help=f'configured project build directory (default {DEFAULT_BUILD})')
    where.add_argument('--simulator', type=Path, help='use this simulator executable; build nothing')
    p.add_argument('--verbose', action='store_true',
                   help="also print the simulator's own messages, such as each component's parameters")
    p.add_argument('--gdb', action='store_true',
                   help='start the GDB server on 127.0.0.1 and print GDB_ENDPOINT 127.0.0.1:<port> on stderr')
    p.add_argument('--gdb-port', type=port_number, metavar='N',
                   help='with --gdb: the port to listen on (default 0: the system chooses)')
    p.add_argument('--interactive', action='store_true',
                   help='show the live terminal, press GPIO buttons with 0–7, and stop with q or Ctrl-C')
    p.add_argument('--pins', action='store_true', help='print GPIO pin changes and applied button presses')
    p.add_argument('--press', type=button_press, action='append', default=[], metavar='CYCLE:PIN',
                   help='press a button on pin 0–7 at CYCLE (repeatable)')
    p.add_argument('--hold-cycles', type=hold_cycles, default=DEFAULT_HOLD_CYCLES, metavar='N',
                   help=f'hold each button for N cycles (default {DEFAULT_HOLD_CYCLES})')
    p.add_argument('--speed', type=decimal_u64, metavar='N',
                   help=f'cap the run at N cycles/second (interactive default {DEFAULT_INTERACTIVE_SPEED}; 0 uncapped)')
    args = parser.parse_args(argv)
    try:
        return run(args)
    except Refused as error:
        for reason in str(error).splitlines():
            print(f'kalam-vp: REFUSED {reason}', file=sys.stderr)
        return REFUSED
    except SimulatorFailed as error:
        print(f'kalam-vp: ERROR {error}', file=sys.stderr)
        return SIMULATOR_FAILED
    except (Cancelled, KeyboardInterrupt):
        print('kalam-vp: ERROR the run was cancelled', file=sys.stderr)
        return SIMULATOR_FAILED


if __name__ == '__main__':
    sys.exit(main())
