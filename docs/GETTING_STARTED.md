# Getting started with DKSF-VP

This guide covers installing the toolchain, cloning the repository, building and testing the
virtual prototype, and building the demo firmware. After cloning, run the remaining commands from
the repository root.

## 1. What you need

- **Linux on x86-64.** Tested on a Debian-based workstation. Ubuntu, including Ubuntu under
  WSL 2 on Windows 11, should work the same way.
- **The igny CLI**, installed with its foundation package. Get it from the
  [Crucible download page](https://ignytion.io/download). Confirm this file exists:
  `~/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3`.
- **A host C and C++ compiler** at `/usr/bin/gcc` and `/usr/bin/g++` (tested with GCC 15.2),
  and **git**. On Ubuntu: `sudo apt install build-essential git`.
- About **2 GB free in `/tmp`** for the RTL checks, and 8 GB of RAM or more.

## 2. Install the tools with igny

```sh
igny tool install systemc --version 3.0.2
igny tool install verilator --version 5.052
igny tool install cmake --version 4.4.5
igny tool install make --version 4.4.1
igny tool install riscv-none-elf-gcc --version 14.2.0
igny tool list
```

`igny tool list` should show `systemc@3.0.2`, `verilator@5.052`, `cmake@4.4.5`, `make@4.4.1` and
`riscv-none-elf-gcc@14.2.0`. igny installs each tool under `~/Crucible/tools/<tool>/<version>/`.
The build looks for the tools there, and refuses any other copy or version, so that everyone
builds with the same tools.

If `igny tool install` fails because the environment variable `CRUCIBLE_ENV` names another
environment, run `unset CRUCIBLE_ENV` and try again.

## 3. Set up the shell

Run this in every new shell before building. It names the tools igny installed (step 5 adds
`BUILD`, the build directory):

```sh
export CRU="$HOME/Crucible"
export PY="$CRU/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
export CMAKE="$CRU/tools/cmake/4.4.5/tool_bin/cmake"
export CTEST="$CRU/tools/cmake/4.4.5/tool_bin/ctest"
export MAKE_BIN="$CRU/tools/make/4.4.1/tool_bin/make"
export RV="$CRU/tools/riscv-none-elf-gcc/14.2.0/tool_bin"
export PATH="$CRU/tools/verilator/5.052/tool_bin:$RV:$PATH"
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
"$CMAKE" -S . -B "$BUILD" -DKALAM_PYTHON="$PY" -DCMAKE_MAKE_PROGRAM="$MAKE_BIN" -DCMAKE_CXX_COMPILER=/usr/bin/g++
"$CMAKE" --build "$BUILD" -j8
"$CTEST" --test-dir "$BUILD" -j8
```

The build should finish with no warnings, and CTest should end with
`100% tests passed`. A first build takes a minute or two.

The tests cover the core, the memories and every peripheral at the untimed (UT) and loosely
timed (LT) levels, the chip composition, the register generator and the GDB server.

## 6. Build the firmware demos

```sh
"$MAKE_BIN" -C fw BUILD="$BUILD/fw"
ls "$BUILD/fw"
```

This builds `blink` and `counters` with riscv-none-elf-gcc 14.2.0 for the Harvard memory map,
and checks that each fits in the 1 KB instruction memory.

## 7. Run the deeper checks (optional)

Each check builds in its own new directory and prints a result line at the end.

```sh
"$PY" -B tests/platform/run_checks.py --build-dir "$BUILD/checks-platform"
"$PY" -B tests/fw/run_checks.py --build-dir "$BUILD/checks-fw"
"$PY" -B tests/cpu/run_debug_checks.py --build-dir "$BUILD/checks-cpu-debug"
"$PY" -B tests/rtl/run_checks.py --build-dir "$(mktemp -u /tmp/kalam-rtl-XXXXXX)"
```

- **Platform:** the wrapper and composition checks, ending in `WRAPPER_CHECKS_PASS`. The
  peripheral, memory, decoder and simulation-control runners in `tests/platform/` take the same
  argument.
- **Firmware:** builds and inspects the demos, ending in `FW_CHECKS_PASS`.
- **CPU debug gate:** ending in `CPU_DEBUG_CHECKS_PASS`.
- **RTL wrappers:** Verilator builds of the probe modules and the CCI view selection. The build
  directory must be new and under `/tmp`, with a name starting `kalam-rtl-`.

## 8. Debug firmware with GDB

The GDB server and its binding to the core are built by step 5. To see a real GDB session drive
the `counters` demo at both levels, with breakpoints, watchpoints, register reads and edits, and memory reads:

```sh
"$PY" -B tests/debug/binding/run.py --build "$BUILD" --rsp-build "$BUILD/debug/rsp" --gdb "$RV/riscv-none-elf-gdb" --firmware "$BUILD/fw/counters.bin"
```

Each scenario prints a `BINDING_..._PASS` line. Attaching your own GDB to a firmware run you
start from the command line comes with the runner (below).

## 9. Running your own firmware

A command-line runner, `kalam_vp.py run <elf> --preset ut|lt`, which loads an ELF, runs it to
`EXIT` and prints its console output, is being built and is not in this release yet.

## Troubleshooting

| Message | Cause and fix |
| --- | --- |
| `KALAM_PIN_REFUSED: select CMake 4.4.5 as igny installs it` | CMake was not run from `~/Crucible/tools/cmake/4.4.5`. Use `"$CMAKE"` from step 3. |
| `KALAM_PIN_REFUSED: SDK must be ~/Crucible/tools/systemc/3.0.2/systemc` | SystemC is missing or elsewhere. Run `igny tool install systemc --version 3.0.2`. |
| `Select the igny foundation Python with -DKALAM_PYTHON=...` | Pass `-DKALAM_PYTHON="$PY"` as in step 5. |
| `KALAM_RUNTIME_LIBRARY_REFUSED` | A different SystemC or CCI library was loaded at run time, for example through `LD_LIBRARY_PATH`. Unset it. |
| `Kalam-SoC firmware needs GNU Make 4.4.1` | Use `"$MAKE_BIN"`, not the system `make`. |
| `firmware needs the managed riscv-none-elf-gcc 14.2.0` | Run `igny tool install riscv-none-elf-gcc --version 14.2.0`. |
| `choose a new /tmp/kalam-rtl-* directory` | The RTL check's build directory exists already or is not under `/tmp`. Use the `mktemp -u` form above. |
| A check stops with no output, or exit code 120 | `/tmp` is full. Free space and run it again. |
