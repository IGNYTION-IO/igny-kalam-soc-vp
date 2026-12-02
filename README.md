# DKSF-VP: a virtual prototype of Kalam-SoC

DKSF-VP is a SystemC/TLM-2.0 virtual prototype of **Kalam-SoC**, the RISC-V microcontroller that
students of Dr. Kalam Silicon Forge (DKSF) design from specification to layout. It is
built by Ignytion IO together with DKSF, and follows the Kalam-SoC Specification v1.2.

The prototype runs the same firmware binary that runs on the chip's RTL. Each block can be
modelled at more than one level of detail, and a student's own RTL block can later be swapped in
through Verilator.

## Getting started

Follow the [setup guide](docs/GETTING_STARTED.md) to install the tools with the `igny` CLI,
clone the repository, build and test the prototype, and try the firmware demos.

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
| RTL level | Verilator build, CCI-selectable wrappers and a KSB pin adapter, proven on probe modules |

**Not there yet:** a command-line runner that loads and runs a firmware ELF (`kalam_vp.py run`);
the SPI slave and SPI boot; the cycle-exact level; the core's blocks in RTL; the temperature
sensor, EEPROM and I/O-expander board devices; the on-screen panel. Until the runner lands,
firmware runs inside the test suites, and `ctest` is the way to see the prototype work.

## Repository map

| Path | What it holds |
| --- | --- |
| `spec/` | The register contract (`regmap.yaml`), its generators and checks ([README](spec/README.md)) |
| `cpu/` | The RV32I instruction-set core and its UT/LT views ([README](cpu/README.md), [debug gate](cpu/DEBUG.md)) |
| `ip/` | Each peripheral, with a datasheet: [GPIO](ip/gpio/datasheet.md), [counters](ip/counters/datasheet.md), [memories](ip/memory/datasheet.md), [KSB decoder](ip/ksb_decoder/datasheet.md), [simulation control](ip/simctl/datasheet.md), [SPI master](ip/spim/datasheet.md), [I2C master](ip/i2cm/datasheet.md), [I2C slave](ip/i2cs/datasheet.md) |
| `devices/` | Board devices: SPI loopback, I2C register device |
| `platform/` | The chip composition and its run and debug sessions ([README](platform/README.md), [interfaces](platform/INTERFACES.md)) |
| `debug/` | The GDB remote-protocol server and its binding to the core ([interfaces](debug/INTERFACES.md), [server](debug/rsp/README.md)) |
| `adapters/` | Verilator wrappers, the KSB pin adapter and tool-readiness probes |
| `fw/` | Firmware start-up, linker script and demos |
| `rtl/` | Generated SystemVerilog register constants |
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
