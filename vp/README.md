# Run a program

`vp/kalam_vp.py run` loads a firmware ELF into the virtual prototype and runs it until the firmware
writes `EXIT` (Spec v1.2.1 SIM-01). It prints what the firmware wrote to `PUTC`, then one result line.

First build the project and the firmware demos (steps 5 and 6 of
[Getting started](../docs/GETTING_STARTED.md)). Then, from the repository root:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD"
```

```text
C=000000000000000a
I=000000000000000e
kalam-vp: PASS exit=0 preset=lt (loosely timed) cycles=350 instret=345 components: soc.cnt0=lt soc.cpu0=lt soc.decoder=lt soc.dmem=lt soc.gpio0=lt soc.imem=lt soc.simctl0=lt
```

The first run builds the simulator, `kalam-vp-sim`, in the build directory. Later runs rebuild it
only when its sources have changed.

## Options

| Option | Meaning |
| --- | --- |
| `--preset ut` | Every component untimed: instructions run one after another with no time. At this level the count is of steps, not clock cycles. |
| `--preset lt` | Every component loosely timed: one 25 MHz clock per instruction, with a one-cycle quantum. |
| `--set views.BLOCK=VIEW` | For `BLOCK` one of `imm_gen`, `alu`, `alu_adder` or `br_cmp`: run that core block as `model` (the default), `rtl` (your Verilated RTL) or `shadow` (both, stopping at the first difference). The keys and values are those of DKSF's `kalam.toml`. See [Your core blocks inside the chip](../docs/CORE_BLOCKS.md). |
| `--max-cycles N` | Stop after N cycles (steps at `ut`) without `EXIT`. The default is 1,000,000 for batch runs. Interactive runs have no default budget. |
| `--interactive` | Show the live GPIO pins and console in a terminal. Press keys 0–7 for the buttons. Stop with `q` or Ctrl-C. |
| `--pins` | Print GPIO changes and applied button presses in simulation order. |
| `--press CYCLE:PIN` | Press a button on pin 0–7 at the given cycle (step at `ut`). Repeat for multiple presses. |
| `--hold-cycles N` | Hold each button for N cycles. The default is 20,000. |
| `--speed N` | Cap execution at N simulated cycles per wall-clock second. Interactive runs default to 100,000 and batch runs are uncapped by default. Use 0 to disable the cap. |
| `--build DIR` | The configured project build directory. The default is `../<clone folder>-build`, next to the clone: for a clone in `igny-kalam-soc-vp`, `../igny-kalam-soc-vp-build`. |
| `--simulator PATH` | Use this simulator executable, and build nothing. |
| `--verbose` | Also print the simulator's own messages, including every component's parameter values. |
| `--gdb` | Start the GDB server on `127.0.0.1` and wait, before the first instruction, until a debugger connects. See [Debug with GDB](#debug-with-gdb). |
| `--gdb-port N` | With `--gdb`: listen on port N. The default, 0, lets the system choose. |

The presets are the files `configs/ut.toml` and `configs/lt.toml`.

## The result line and exit codes

The result line names the preset and the counts. It also names every component the simulator built,
with the level it ran at, as the simulator reports it. When a core block runs as `rtl` or
`shadow`, the line ends with the views, for example `views: br_cmp=shadow`.

`igny run` does not pass these codes on. It ends with status 0 when the runner exits 0, and with
status 1 for every other code, printing `Script failed (exit code N)` with the runner's code. A
script or CI job that acts on the exit code runs the runner directly with the igny foundation
Python, as igny installs it ([Getting started](../docs/GETTING_STARTED.md)):

```sh
"$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3" -I -B vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD"
echo $?
```

| Exit code | Result line | Meaning |
| --- | --- | --- |
| 0 | `PASS exit=0` | The firmware wrote `EXIT` with the value 0. |
| 1 | `FAIL exit=N` | The firmware wrote `EXIT` with another value, N. |
| 2 | `REFUSED …` | Nothing ran: a bad argument, an unknown preset, an ELF that cannot run on this chip, or a configuration the platform does not admit. |
| 3 | `BUDGET …` | `--max-cycles` ran out before `EXIT`. |
| 4 | `ERROR …` | The simulator could not be found or built, the model stopped with an error, for example an undefined peripheral access (MAP-03) or any access to the SPI and I2C blocks (see [Limits](#limits)), or the chip did not use the views asked for. Also a debugger's `kill`, and a non-interactive run cancelled with Ctrl-C. |
| 5 | `SHADOW …` | A block in `shadow` view gave a different output from its model. The line names the block and port, both values, the cycle and the pc. |
| 6 | `HALT cause=… pc=0x… instret=N` | The CPU halted before `EXIT` (CORE-09 to CORE-11). The cause is `ecall`, `ebreak`, `illegal` (an illegal instruction), `misaligned_load`, `misaligned_store` or `misaligned_target` (a jump or branch to an address that is not a multiple of 4). The pc is the halting instruction's, which does not retire: `instret` counts the instructions before it. |
| 7 | `STOPPED by the user at cycle N` | A user pressed `q` or Ctrl-C during an interactive run. |

## Watch the GPIO pins

Run the firmware runner directly with the managed Python when using a terminal:

```sh
"$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3" -I -B vp/kalam_vp.py run "$BUILD/fw/blink.elf" --preset lt --build "$BUILD" --interactive --speed 2000
```

The status line shows the eight GPIO pins as lights, then the current cycle, the pin states and the
corresponding chip time at 25 MHz. A lit LED is `●`, an LED that is off is `○` and an input, a
button, is `□`; in text the states are `on`, `off` and `in`. On a narrow terminal the text pin
states are left out. The firmware console appears above the status line. Interactive mode needs a terminal on stdin and stdout and cannot be combined
with `--gdb`. Pausing the terminal also pauses simulation when pending live output fills the socket.

The board is enabled by `--interactive`, `--pins` or `--press`. A button can drive a pin while its
output enable is clear. Pressing an LED output has no effect. Pressing a held button extends the hold.
The applied inputs appear in an `inputs=<cycle>:<pin>,…` line before the final result. Pass those
pairs back as individual `--press` options with the same firmware, preset and hold time to replay the
inputs. To replay the execution up to a user stop, use the reported stop cycle as `--max-cycles`.

With `--pins`, the runner prints records like these before the input list and final result:

```text
kalam-vp: gpio cycle=17 out=0x01 oe=0x01
kalam-vp: press cycle=200 pin=7
```

### Live socket framing

Interactive mode uses an inherited Unix `SOCK_SEQPACKET` socket. Each packet starts with one
ASCII tag. Cycle fields have eight bytes in unsigned big-endian order. The simulator sends:

| Tag | Payload |
| --- | --- |
| `C` | One console byte. |
| `G` | Cycle, one OUT byte, one OE byte. |
| `P` | Cycle and one applied button number from 0 to 7. |
| `S` | Cycle for a status refresh. |

The runner sends `B` followed by one button number from 0 to 7, or `Q` with no payload to stop.
The simulator assigns a cycle to each applied input and writes the run outcome to its result file.

## Debug with GDB

With `--gdb`, the runner starts the simulator's GDB server and prints one line on stderr when a
debugger can connect:

```text
GDB_ENDPOINT 127.0.0.1:41537
```

The runner prints it once, and no other line the runner prints holds `GDB_ENDPOINT`. The
simulator writes the address, `127.0.0.1:<port>` on one line, to a file the runner gives it; the
runner checks that file and prints the line itself. It never takes the address from the
simulator's standard output or standard error, and where it shows the simulator's own messages
(with `--verbose`, or with an error) it writes that word as `GDB-ENDPOINT`. The run ends with
`ERROR` (exit code 4) when that file is not a regular file, when it holds anything else or another
port than `--gdb-port` asked for, when the simulator finishes without writing it, and when the
simulator is still running 20 seconds after it started without having written it.

`igny run` passes this line on as soon as it is printed when it runs in a terminal. A script
that reads the line runs the runner directly with the igny foundation Python, as for the exit
codes above.

The firmware waits there, before its first instruction. Connect GDB to that address with the
firmware's ELF for the symbols:

```sh
igny run riscv-none-elf-gdb "$BUILD/fw-debug/counters.elf" -ex "target remote 127.0.0.1:41537"
```

Build the firmware with `EXTRA_CFLAGS="-g -Og"` to debug it by source line; step 8 of
[Getting started](../docs/GETTING_STARTED.md) has the commands.

The run keeps its meaning under the debugger. After `detach`, or `continue` to the end, the
console output, the counts and the result line are those of the same run without a debugger, and
so is the exit code. `kill` in GDB ends the run with `ERROR` (exit code 4), never `PASS`. Ctrl-C
in GDB stops the firmware; Ctrl-C in the runner's terminal cancels the run (`ERROR`, exit code 4)
and stops the simulator and anything it started. `--max-cycles` counts simulated cycles only, so time spent stopped in
the debugger does not use it up.

The runner refuses a `--gdb-port` that another program is using, and a simulator built without the
GDB server.

## What the ELF must be

The runner checks the ELF before anything runs, and refuses it with the reason when:

- it is not a 32-bit, little-endian RISC-V executable;
- it was built for compressed instructions, a floating-point ABI or RV32E (the chip runs plain
  RV32I with the ilp32 ABI);
- its entry point is not the reset vector `0x0000_0000` (MAP-04);
- a segment lies outside the 1 KB instruction memory at `0x0000_0000` and the 256 B data memory at
  `0x1000_0000` (MAP-05), or overlaps another segment, or has a load address different from its
  run address;
- it puts initialised data in data memory. Data memory starts at zero (MEM-04), and the loader
  writes instruction memory only, so firmware sets such values in code. Zero-filled data (`.bss`)
  is accepted.

The firmware built by `fw/Makefile` meets all of these.

## Limits

- Only the Spec v1.2.1 default chip (1 KB IMEM, 256 B DMEM) and the `ut` and `lt` presets run.
- The SPI and I2C blocks are not in the chip yet. Firmware that reads or writes one of their
  registers stops the run with `ERROR … code=IP_NOT_IMPLEMENTED` and exit code 4.
- One debugger at a time, on `127.0.0.1` only. With `--gdb` the run always waits for a debugger
  before the first instruction.
- The runner does not yet take a settings file or other `--set` settings than the views, and
  does not print the full configuration or each component's known deviations.
