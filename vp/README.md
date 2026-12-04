# Run a program

`vp/kalam_vp.py run` loads a firmware ELF into the virtual prototype and runs it until the firmware
writes `EXIT` (Spec v1.2 SIM-01). It prints what the firmware wrote to `PUTC`, then one result line.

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
| `--set views.alu_adder=VIEW`, `--set views.br_cmp=VIEW` | Run that core block as `model` (the default), `rtl` (your Verilated RTL) or `shadow` (both, stopping at the first difference). The keys and values are those of DKSF's `kalam.toml`. See [Your core blocks inside the chip](../docs/CORE_BLOCKS.md). |
| `--max-cycles N` | Stop after N cycles (steps at `ut`) without `EXIT`. The default is 1000000. |
| `--build DIR` | The configured project build directory. The default is `../<clone folder>-build`, next to the clone: for a clone in `igny-kalam-soc-vp`, `../igny-kalam-soc-vp-build`. |
| `--simulator PATH` | Use this simulator executable, and build nothing. |
| `--verbose` | Also print the simulator's own messages, including every component's parameter values. |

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
| 4 | `ERROR …` | The simulator could not be found or built, the model stopped with an error, for example an undefined peripheral access (MAP-03), or the chip did not use the views asked for. |
| 5 | `SHADOW …` | A block in `shadow` view gave a different output from its model. The line names the block and port, both values, the cycle and the pc. |
| 6 | `HALT cause=… pc=0x… instret=N` | The CPU halted before `EXIT` (CORE-09 to CORE-11). The cause is `ecall`, `ebreak`, `illegal` (an illegal instruction), `misaligned_load`, `misaligned_store` or `misaligned_target` (a jump or branch to an address that is not a multiple of 4). The pc is the halting instruction's, which does not retire: `instret` counts the instructions before it. |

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

- Only the Spec v1.2 default chip (1 KB IMEM, 256 B DMEM) and the `ut` and `lt` presets run.
- Untimed runs slow down as they get longer; use `lt` for programs that run many cycles.
- The runner does not yet take a settings file or other `--set` settings than the two views, and
  does not print the full configuration or each component's known deviations.
