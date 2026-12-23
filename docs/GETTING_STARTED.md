# Getting started with DKSF-VP

This guide covers installing the toolchain, cloning the repository, building and testing the
virtual prototype, and building the demo firmware. After cloning, run the remaining commands from
the repository root.

## 1. What you need

- **Linux on x86-64.** The build and tests were run on Ubuntu 22.04 and on a Debian-based
  workstation. Ubuntu under WSL 2 on Windows 11 should work the same way. The SystemC library that
  igny installs needs glibc 2.34 or newer; `ldd --version` shows yours.
- **The igny CLI**, installed with its foundation package. Get it from the
  [Crucible download page](https://ignytion.io/download). Confirm this file exists:
  `~/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3`.
- **A host C and C++ compiler** at `/usr/bin/gcc` and `/usr/bin/g++` (tested with GCC 11.4,
  Ubuntu 22.04's default, and GCC 15.2),
  and **git**. On Ubuntu: `sudo apt install build-essential git`.
- About **2 GB free in `/tmp`** for the RTL checks, and 8 GB of RAM or more.

## 2. Install the tools with igny

First, add the tool definition for CMake (skip this if `igny tool show cmake` reports
`Known    : yes`):

```sh
mkdir -p ~/.ignytion/.crucible/registry/tools
cat > ~/.ignytion/.crucible/registry/tools/cmake.toml <<'EOF'
[tool]
name = "cmake"
description = "Kitware CMake build-system generator, with ctest and cpack"
homepage = "https://cmake.org"
domains = ["Toolchain", "Build"]
priority = ["artifact"]
provides = ["cmake", "ctest", "cpack"]

[tool.artifact]
executable = "tool_bin/cmake"
strip_components = 0
EOF
```

Then start igny in the shell (`igny` accepts only `init` until you do), refresh its catalogue,
create an igny environment for the prototype and bind the tools to it. The RISC-V cross-compiler is a compiler toolchain,
so igny installs it with `igny compiler install`:

```sh
igny init
igny cache sync
igny env create kalam-vp
igny tool install systemc --version 3.0.2 --env kalam-vp
igny tool install verilator --version 5.052 --env kalam-vp
igny tool install cmake --version 4.4.5 --env kalam-vp
igny tool install make --version 4.4.1 --env kalam-vp
igny compiler install riscv-none-elf-gcc --version 14.2.0 --env kalam-vp
igny env show kalam-vp
```

`igny env show kalam-vp` should list `systemc 3.0.2`, `verilator 5.052`, `cmake 4.4.5`,
`make 4.4.1` and `riscv-none-elf-gcc 14.2.0`. igny installs each tool under
`~/Crucible/tools/<tool>/<version>/`. The build looks for the tools there, and refuses any other
copy or version, so that everyone builds with the same tools.

If `igny tool install` or `igny compiler install` fails because the environment variable
`CRUCIBLE_ENV` names another environment, run `unset CRUCIBLE_ENV` and try again.

## 3. Set up the shell

Run this in every new shell before building. `igny init` sets up igny in the shell, and
`CRUCIBLE_ENV` selects the `kalam-vp` environment from step 2. From then on, `igny run <tool>`
runs that environment's tools (`cmake`, `ctest`, `make`, ...), and `igny run <script.py>` runs
the project's Python scripts with the igny foundation Python. The last line keeps Python from
writing `__pycache__` folders into the source tree:

```sh
igny init
export CRUCIBLE_ENV=kalam-vp
export PYTHONDONTWRITEBYTECODE=1
```

## 4. Get the source

```sh
git clone https://github.com/IGNYTION-IO/igny-kalam-soc-vp.git
cd igny-kalam-soc-vp
```

## 5. Build and test

Build outside the source tree; the build refuses a directory inside it. These commands use
`../igny-kalam-soc-vp-build`, next to your clone:

```sh
export BUILD="$PWD/../igny-kalam-soc-vp-build"
igny run cmake -S . -B "$BUILD"
igny run cmake --build "$BUILD" -j8
igny run ctest --test-dir "$BUILD" -j8
```

The build should finish with no warnings, and CTest should end with
`100% tests passed`. A first build takes a minute or two. The first CTest run also builds a second
simulator, with the Week 1 lab's split adder, so it takes longer than the runs after it.

The tests cover the core, the memories and every peripheral model at the untimed (UT) and loosely
timed (LT) levels, the chip composition, the RTL core blocks, the firmware demos and the GDB
server. The SPI and I2C models are tested on their own, because they are not in the chip yet
([what works today](../README.md#what-works-today)).

## 6. Build the firmware demos

```sh
igny run make -C fw BUILD="$BUILD/fw"
ls "$BUILD/fw"
```

This builds the six demos, `blink`, `counters`, `toggle`, `button_counter`, `registers` and
`week1_arith`, with riscv-none-elf-gcc 14.2.0 for the Harvard memory map, and checks that each fits
in the 1 KB instruction memory.

## 7. Run the deeper checks (optional)

Each check builds in its own new directory and prints a result line at the end.

```sh
igny run tests/platform/run_checks.py --build-dir "$BUILD/checks-platform"
igny run tests/fw/run_checks.py --build-dir "$BUILD/checks-fw"
igny run tests/cpu/run_debug_checks.py --build-dir "$BUILD/checks-cpu-debug"
igny run tests/rtl/run_checks.py --build-dir "$(mktemp -u /tmp/kalam-rtl-XXXXXX)"
```

- **Platform:** the wrapper and composition checks, ending in `WRAPPER_CHECKS_PASS`. The
  peripheral, memory, decoder and simulation-control runners in `tests/platform/` take the same
  argument.
- **Firmware:** builds and inspects the demos, ending in `FW_CHECKS_PASS`.
- **CPU debug gate:** ending in `CPU_DEBUG_CHECKS_PASS`.
- **RTL wrappers:** Verilator builds of the probe modules and the CCI view selection. The build
  directory must be new and under `/tmp`, with a name starting `kalam-rtl-`.

## 8. Debug firmware with GDB

Build the `counters` demo with debug information, in its own directory. `EXTRA_CFLAGS` adds flags
to the firmware build: `-g` adds the symbols, and `-Og` keeps the code close to the source so that
stepping follows the lines. `DEMOS=counters` builds only that demo: at `-Og` the `registers` demo
no longer fits the 1 KB instruction memory, and building all six stops with an error:

```sh
igny run make -C fw BUILD="$BUILD/fw-debug" EXTRA_CFLAGS="-g -Og" DEMOS=counters
```

In one terminal, run the firmware with `--gdb`:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw-debug/counters.elf" --preset lt --build "$BUILD" --gdb
```

The runner prints the address a debugger connects to, for example
`GDB_ENDPOINT 127.0.0.1:41537`, and the firmware waits before its first instruction until one
connects. The system chooses the port; `--gdb-port 3333` asks for port 3333, and the run is
refused if that port is in use.

In a second terminal, set up as in step 3, start GDB with the same ELF, for its symbols, and
connect it to that address:

```sh
igny run riscv-none-elf-gdb "$BUILD/fw-debug/counters.elf" -ex "target remote 127.0.0.1:41537"
```

From there the usual GDB commands work: `break main`, `continue`, `next` and `step`,
`info registers`, `x/4xw 0x10000000` to read data memory, and Ctrl-C to stop a running program.
`detach` lets the firmware run on to `EXIT`. The runner then prints the console output and the
result line exactly as a run without a debugger does. `kill` ends the run: the runner prints
`ERROR` and exits with code 4. Ctrl-C in the runner's terminal cancels the run the same way.

Graphical GDB front ends such as Seer are not covered here.

To see a scripted GDB session drive the `counters` demo at both levels, with breakpoints,
watchpoints, register reads and edits, and memory reads:

```sh
igny run tests/debug/binding/run.py --build "$BUILD" --rsp-build "$BUILD/debug/rsp" --gdb "$HOME/Crucible/tools/riscv-none-elf-gcc/14.2.0/tool_bin/riscv-none-elf-gdb" --firmware "$BUILD/fw/counters.bin"
```

Each scenario prints a `BINDING_..._PASS` line.

## 9. Running your own firmware

`vp/kalam_vp.py run <elf> --preset ut|lt` loads a firmware ELF, runs it to `EXIT` and prints its
console output and a result line:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD"
```

Its options, result line and exit codes are in [Run a program](../vp/README.md). To run your own
RTL for `alu`, `alu_adder`, `imm_gen` or `br_cmp` inside the chip, see
[Your core blocks inside the chip](CORE_BLOCKS.md).

## Troubleshooting

| Message | Cause and fix |
| --- | --- |
| `KALAM_PIN_REFUSED: select CMake 4.4.5 as igny installs it` | CMake was not run from `~/Crucible/tools/cmake/4.4.5`. Run it as `igny run cmake` with `CRUCIBLE_ENV=kalam-vp` (step 3). |
| `KALAM_PIN_REFUSED: SDK must be ~/Crucible/tools/systemc/3.0.2/systemc` | SystemC is missing or elsewhere. Run `igny tool install systemc --version 3.0.2 --env kalam-vp`. |
| `use the managed Python 3.12.10 interpreter` | The script ran with another Python. Run `igny init`, then start it with `igny run`. |
| `KALAM_RUNTIME_LIBRARY_REFUSED` | A different SystemC or CCI library was loaded at run time, for example through `LD_LIBRARY_PATH`. Unset it. |
| `Kalam-SoC firmware needs GNU Make 4.4.1` | Run `igny run make`, not the system `make`. |
| `firmware needs the managed riscv-none-elf-gcc 14.2.0` | Run `igny compiler install riscv-none-elf-gcc --version 14.2.0 --env kalam-vp`. |
| `choose a new /tmp/kalam-rtl-* directory` | The RTL check's build directory exists already or is not under `/tmp`. Use the `mktemp -u` form above. |
| A check stops with no output, or exit code 120 | `/tmp` is full. Free space and run it again. |
