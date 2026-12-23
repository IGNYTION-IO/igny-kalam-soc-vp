# DKSF-VP: a virtual prototype of Kalam-SoC

## About

SystemC/TLM-2.0 virtual prototype of Kalam-SoC, the open-source RISC-V (Eklavya-RV32I) capstone
chip of Silicon Setu's Dr. Kalam Silicon Forge. Boot the whole chip and run real firmware on a
laptop from Day 1, then swap in your own RTL block by block. Built by Ignytion IO on Crucible.

DKSF-VP is a SystemC/TLM-2.0 virtual prototype of **Kalam-SoC**, the RISC-V microcontroller that
students of Dr. Kalam Silicon Forge (DKSF) design from specification to layout. It is
built by Ignytion IO together with DKSF, and follows the Kalam-SoC Specification v1.2.1.

The prototype runs the same firmware binary that runs on the chip's RTL. Each block can be
modelled at more than one level of detail, and a student's own RTL block can be swapped in through
Verilator: today the ALU, the immediate generator and the branch comparator, with more core blocks
to follow. The SPI and I2C blocks are not in the chip prototype yet
([what works today](#what-works-today)).

## Getting started

Follow the [setup guide](docs/GETTING_STARTED.md) to install the tools with the `igny` CLI,
clone the repository, build and test the prototype, and try the firmware demos. To run firmware
with your own core blocks, continue with
[Your core blocks inside the chip](docs/CORE_BLOCKS.md), or work through the
[Week 1 lab](docs/WEEK1_LAB.md) step by step with your adder and comparator. The [cheat sheet](docs/CHEATSHEET.md) has
every command on one page.

## Try the demos

Three demos run on a small demo board: each GPIO pin the firmware drives is an LED, and each pin
it reads is a button. Build the firmware first (step 6 of the [setup guide](docs/GETTING_STARTED.md)),
then run the demos from the repository root, in the same shell, so that `$BUILD` is set. The live
view needs a terminal, which `igny run` does not give, so these commands call the igny Python
directly:

```sh
PY="$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
```

The bottom line of the view draws the eight pins as lights (`●` a lit LED, `○` an LED that is off,
`□` a button), then shows the cycle, the pins as text (`on`, `off`, `in`) and the time on the real
chip. Text the firmware prints appears above it.

**Toggle.** A light runs from LED 0 to LED 7 and back, then every LED flips twice. Just watch; it
ends by itself after about ten seconds.

```sh
"$PY" -I -B vp/kalam_vp.py run "$BUILD/fw/toggle.elf" --preset lt --build "$BUILD" --interactive
```

**Button counter.** Press `6` to count up and `7` to count down. Each change prints `count=<n>`,
and LEDs 0 to 4 show the count in binary, from 0 to 31 (one more than 31 is 0 again). Press `5`
when you are done.

```sh
"$PY" -I -B vp/kalam_vp.py run "$BUILD/fw/button_counter.elf" --preset lt --build "$BUILD" --interactive
```

**Register tour.** The firmware checks the GPIO and counter registers and the data memory, and
prints one line per step. `5 TGL ff OUT f3`, for example, means: writing `ff` to `OUT_TGL`
flipped every bit of `OUT`, which now reads `f3`. No keys needed; it ends with `PASS` when every
step holds.

```sh
"$PY" -I -B vp/kalam_vp.py run "$BUILD/fw/registers.elf" --preset lt --build "$BUILD" --interactive
```

Press `q` or Ctrl-C to stop a demo early. At the end, the runner lists the buttons you pressed as
`inputs=<cycle>:<pin>,…`. Run the same command without `--interactive`, with each pair as
`--press <cycle>:<pin>`, and you get exactly the same run again (for a run you stopped at cycle N,
add `--max-cycles N`). The [runner's guide](vp/README.md) has every option.

## Project poster

<a href="Kalam-SoC_ignytion_VP.png">
  <img src="Kalam-SoC_ignytion_VP.png" alt="Kalam-SoC virtual prototype project poster" width="680">
</a>

[View the full-size poster](Kalam-SoC_ignytion_VP.png).

## The chip

| | Kalam-SoC |
| --- | --- |
| Processor | RV32I, 37 base instructions, one instruction per clock |
| Memory | Harvard: 1 KB instruction memory, 256 B data memory (configurable) |
| Bus | Kalam Simple Bus (KSB): one master, single-cycle accesses |
| Peripherals | GPIO (8 pins), cycle and instruction counters, SPI master and slave, I2C master and slave, simulation control (console output and exit) |
| Target | SKY130, 25 MHz |

## What works today

Firmware can use GPIO, the counters and simulation control. **The SPI and I2C blocks are not in the
chip yet:** the SPI master and slave and the I2C master and slave are models that so far run only in
their own tests. Firmware that reads or writes a register of any of the four stops the run with
`ERROR … code=IP_NOT_IMPLEMENTED` and exit code 4.

| Area | State |
| --- | --- |
| RV32I core | Untimed (UT) and loosely timed (LT) |
| Memories, KSB address decoder | UT and LT |
| GPIO, counters, simulation control | UT and LT |
| Demo board | LEDs and buttons on the eight GPIO pins: live in the terminal (`--interactive`), or scripted and printed (`--press`, `--pins`) ([Try the demos](#try-the-demos)) |
| SPI master, with an SPI loopback board device | Model only, at UT and LT; not in the chip yet |
| SPI slave, with its boot port and mailbox, and an SPI boot host for its tests | Model only, at UT and LT; not in the chip yet. Three points that the specification leaves open are labelled provisional |
| I2C master, with an I2C register board device | Model only, at UT and LT; not in the chip yet. Follows Specification v1.2.1 |
| I2C slave | Model only, at UT and LT; not in the chip yet. Follows Specification v1.2.1. One point that the specification leaves open, the clock edge on which the register pointer moves on after a byte that the master reads, follows the reference RTL and is labelled provisional |
| GDB debugging | A GDB remote-protocol server bound to the core: breakpoints, watchpoints (including peripheral addresses; a write-only register needs `awatch`), single-step, register reads and writes, and memory reads, at UT and LT. Attach GDB to a firmware run from the command line with `vp/kalam_vp.py run <elf> --preset ut\|lt --gdb` ([step 8 of the setup guide](docs/GETTING_STARTED.md#8-debug-firmware-with-gdb)) |
| Register map | Generated from the specification: C++ register banks, the firmware header `fw/kalam.h` and SystemVerilog constants |
| Firmware | Start-up code, linker layout, and six demos: `blink`, `counters`, `toggle`, `button_counter`, `registers` and `week1_arith` |
| Running firmware | `vp/kalam_vp.py run <elf> --preset ut\|lt` runs an ELF to its end and prints the console output and a result line: PASS, FAIL, BUDGET, SHADOW, HALT (the CPU stopped on an illegal instruction, ECALL/EBREAK or a misaligned access) or ERROR, each with its own exit code ([all of them](vp/README.md#the-result-line-and-exit-codes)) |
| Your core blocks | The ALU (`alu`), its adder alone (`alu_adder`), the immediate generator (`imm_gen`) and the branch comparator (`br_cmp`) can each run as the C++ model, as your own SystemVerilog compiled by Verilator, or as both side by side (shadow), which stops at the first instruction where they disagree. At UT and LT. Reference RTL and student wrappers are included ([guide](docs/CORE_BLOCKS.md)) |
| RTL level | Verilator build, CCI-selectable wrappers and a KSB pin adapter, proven on probe modules |

**Not there yet:** the other core blocks as your own RTL inside the chip (the program counter and
the register file come next); SPI and I2C inside the chip; booting the chip over SPI; the
cycle-exact level; the temperature sensor, EEPROM and I/O-expander board devices.

## Repository map

| Path | What it holds |
| --- | --- |
| `spec/` | The register contract (`regmap.yaml`), its generators and checks ([README](spec/README.md)) |
| `cpu/` | The RV32I instruction-set core and its UT/LT views ([README](cpu/README.md), [debug gate](cpu/DEBUG.md)) |
| `ip/` | Each peripheral, with a datasheet: [GPIO](ip/gpio/datasheet.md), [counters](ip/counters/datasheet.md), [memories](ip/memory/datasheet.md), [KSB decoder](ip/ksb_decoder/datasheet.md), [simulation control](ip/simctl/datasheet.md), [SPI master](ip/spim/datasheet.md), [I2C master](ip/i2cm/datasheet.md), [I2C slave](ip/i2cs/datasheet.md) |
| `devices/` | Board devices: the demo board's LEDs and buttons, SPI loopback, I2C register device |
| `platform/` | The chip composition and its run and debug sessions ([README](platform/README.md), [interfaces](platform/INTERFACES.md)) |
| `debug/` | The GDB remote-protocol server and its binding to the core ([interfaces](debug/INTERFACES.md), [server](debug/rsp/README.md)) |
| `adapters/` | Verilator wrappers and core-block adapters, the KSB pin adapter and tool-readiness probes |
| `fw/` | Firmware start-up, linker script and demos |
| `vp/`, `configs/` | The firmware runner, `kalam_vp.py` ([README](vp/README.md)), and its `ut` and `lt` presets |
| `rtl/` | Generated SystemVerilog register constants; the reference core blocks and student wrappers from DKSF's Kalam-SoC kit ([README](rtl/core/README.md)) |
| `cmake/` | Tool pinning for SystemC and Verilator |
| `tests/` | Unit, integration, mutation and RTL checks |

## Tools

All tools come from Ignytion's Crucible through the igny CLI: SystemC 3.0.2 with CCI 1.0.2,
Verilator 5.052, CMake 4.4.5, GNU Make 4.4.1, the riscv-none-elf-gcc 14.2.0 toolchain (with GDB),
and the igny foundation Python 3.12.10. The build pins these versions and refuses others, so
every user builds with the same tools. A host C++ compiler is also needed.

## Specification

Kalam-SoC and its specification are by Dr. Kalam Silicon Forge. The specification documents are
not part of this repository; the register contract in `spec/regmap.yaml` cites their
requirement IDs (for example `MAP-05`, `I2CM-07`).
