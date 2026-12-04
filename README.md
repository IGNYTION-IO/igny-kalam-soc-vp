# DKSF-VP: a virtual prototype of Kalam-SoC

## About

Cycle-exact SystemC/TLM-2.0 virtual prototype of Kalam-SoC, the open-source RISC-V (Eklavya-RV32I) capstone chip of Silicon Setu's Dr. Kalam Silicon Forge. Boot the whole chip and run real firmware on a laptop from Day 1, then swap in your own RTL block by block. Built by Ignytion IO on Crucible.

DKSF-VP is a SystemC/TLM-2.0 virtual prototype of **Kalam-SoC**, the RISC-V microcontroller that students of Dr. Kalam Silicon Forge (DKSF) design from specification to layout. It is built by Ignytion IO together with DKSF, and follows the Kalam-SoC Specification v1.2.

The prototype runs the same firmware binary that runs on the chip's RTL. Each block can be modelled at more than one level of detail, and a student's own RTL block can be swapped in through Verilator: today the core's adder and branch comparator, with more core blocks to follow.

## Getting started

Follow the [setup guide](docs/GETTING_STARTED.md) to install the tools with the `igny` CLI,
clone the repository, build and test the prototype, and try the firmware demos. To run firmware
with your own adder or branch comparator, continue with
[Your core blocks inside the chip](docs/CORE_BLOCKS.md).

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

| Area | State |
| --- | --- |
| RV32I core | Untimed (UT) and loosely timed (LT) |
| Memories, KSB address decoder | UT and LT |
| GPIO, counters, simulation control | UT and LT |
| SPI master, with an SPI loopback board device | UT and LT |
| I2C master, with an I2C register board device | UT and LT |
| I2C slave | UT and LT; its bus-edge timing follows the reference RTL and is labelled provisional until the specification names it |
| GDB debugging | A GDB remote-protocol server bound to the core: breakpoints, watchpoints (including peripheral addresses), single-step, register reads and writes, and memory reads, at UT and LT |
| Register map | Generated from the specification: C++ register banks, the firmware header `fw/kalam.h` and SystemVerilog constants |
| Firmware | Start-up code, linker layout, and the `blink` and `counters` demos |
| Running firmware | `vp/kalam_vp.py run <elf> --preset ut\|lt` runs an ELF to its end and prints the console output and a result line: PASS, FAIL, BUDGET, SHADOW, HALT (the CPU stopped on an illegal instruction, ECALL/EBREAK or a misaligned access) or ERROR, each with its own exit code |
| Your core blocks | The core's adder (`alu_adder`, part of the ALU) and branch comparator (`br_cmp`) can each run as the C++ model, as your own SystemVerilog compiled by Verilator, or as both side by side (shadow), which stops at the first instruction where they disagree. At UT and LT. Reference RTL and student wrappers are included ([guide](docs/CORE_BLOCKS.md)) |
| RTL level | Verilator build, CCI-selectable wrappers and a KSB pin adapter, proven on probe modules |

**Not there yet:** the other core blocks as your own RTL (the whole ALU and the immediate
generator come next, then the program counter and the register file); attaching GDB to a run
started from the command line; the SPI slave and SPI boot; the cycle-exact level; the temperature
sensor, EEPROM and I/O-expander board devices; the on-screen panel.

## Repository map

| Path | What it holds |
| --- | --- |
| `spec/` | The register contract (`regmap.yaml`), its generators and checks ([README](spec/README.md)) |
| `cpu/` | The RV32I instruction-set core and its UT/LT views ([README](cpu/README.md), [debug gate](cpu/DEBUG.md)) |
| `ip/` | Each peripheral, with a datasheet: [GPIO](ip/gpio/datasheet.md), [counters](ip/counters/datasheet.md), [memories](ip/memory/datasheet.md), [KSB decoder](ip/ksb_decoder/datasheet.md), [simulation control](ip/simctl/datasheet.md), [SPI master](ip/spim/datasheet.md), [I2C master](ip/i2cm/datasheet.md), [I2C slave](ip/i2cs/datasheet.md) |
| `devices/` | Board devices: SPI loopback, I2C register device |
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
