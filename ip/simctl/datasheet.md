# Simulation control — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2.1 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused).

**Specification IDs covered:** section 7 simulation control register table, SIM-01, CORE-13 (EXIT
is an ordinary retired store), RST-01, section 3 register access rules and memory map ("word
only"), MAP-03, MAP-06, KSB-04 (bus access admission).

## Purpose

Two write-only registers through which firmware talks to the simulator. A store to `PUTC` prints
its low byte as a character. A store to `EXIT` ends the simulation: code 0 is a pass, any other
value is a fail code. Simulation control exists only in simulation and the virtual prototype
(SIM-01).

The block never ends the run itself (contract C8). It reports each committed store on a host port,
at the clock edge that retires it, and the platform decides what an EXIT does.

## Registers

<!-- registers:begin -->
Instance `soc.simctl0`, base 0x20000F00, window 256 bytes. Generated from the register bank; do not edit by hand.

| Offset | Register | Access | Reset | Fields | References |
| --- | --- | --- | --- | --- | --- |
| 0x00 | PUTC | WO | none (no storage) | CHARACTER[7:0] WO | SPEC:7:p10,SIM-01,SPEC:3:p3 |
| 0x04 | EXIT | WO | none (no storage) | CODE[31:0] WO | SPEC:7:p10,SIM-01,SPEC:3:p3 |
<!-- registers:end -->

Access rules (section 3): a read of `PUTC` or `EXIT` returns 0 and reports nothing. A word access
to a register-less offset in the window reads 0 and ignores a write (MAP-06). The window is word
only: a byte, halfword or partial-enable access is undefined (MAP-03), answers with an error, and
prints or ends nothing. `PUTC` data bits [31:8] are not printed.

## Store effects

| Store | Reported on | Value | When |
| --- | --- | --- | --- |
| `PUTC` | `console` | `wdata[7:0]` | At edge `c + 1` of a store in cycle `c` |
| `EXIT` | `exit_out` | `wdata[31:0]`, 0 = pass | At edge `c + 1` of a store in cycle `c`: the edge on which both counters increment (CORE-13) |

Every committed store is one event. Two equal characters are two calls, and a second `EXIT` is
reported like the first if the platform has not stopped.

**Reset.** A store accepted in the first cycle with reset asserted is cancelled by the reset edge
(contract R4). It prints nothing and ends nothing; it is counted in `cancelled_by_reset` with one
`reset-cancel` at `SC_INFO`. A run therefore never ends on a cancelled `EXIT`.

**What the platform must do with EXIT.** At LT the CPU may run ahead of kernel time. The platform
registers a commit barrier over the `EXIT` register, so that the CPU synchronises at the store's
commit edge, and settles every IP at that edge before it observes stop. `settle(t)` at that edge
delivers the `EXIT` record if the view's own wake-up has not already done so. The `delay` passed
to `exit_request` makes `sc_time_stamp() + delay` that edge's time. At UT the record is delivered
before the store's `b_transport` returns.

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `abstraction` | sim | the view's rung | `ut` on the UT view, `lt` on the LT view | UT, LT | model-only | Selects the timing view; never the chip |
| `trace_tx` | sim | false | true, false | UT, LT | model-only | One trace line per bus access; never the chip |

The instance count and slot are composition facts the platform owns (`regmap.yaml`,
`composition_parameters`), not parameters of the instance.

Every value is checked once, at end of elaboration, whether it came from a preset, the constructor
or a write during elaboration. A refused value is reported with `kalam/config/refused`, and the
platform stops. Every parameter is then locked.

## Variant behaviors

None in the VP. SIM-01's silicon behavior, where the region decodes but reads 0 and ignores
writes, belongs to an RTL build without `KALAM_SIM`. The VP always models simulation, and no
parameter selects the silicon behavior.

## Rungs and deviations

None. Both rungs report the same records for the same stores.

**LT.** Every access belongs to the cycle of its annotated time. Records reach the host ports
stamped with their clock edge, delivered by the view's own wake-up or by `settle`, with no later
access needed.

**UT.** Each bus access is one cycle, and its record is delivered before the access returns.
Reset and `boot_hold` are platform calls.

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` | `tlm_utils::simple_target_socket<…, 32>` | target | `b_transport` and `transport_dbg`; no DMI; offsets 0–0xFF |
| `console` | `sc_port<console_if>` (zero or more) | out | `put_char(character, delay)`; printed at now + delay |
| `exit_out` | `sc_port<exit_if>` (must be bound; checked at end of elaboration) | out | `exit_request(code, delay)`; the run ends at now + delay, after that edge settles |

An unbound `exit_out` is refused at end of elaboration (`exit_out is unbound`): an `EXIT` nothing
receives would be lost, and the run would only time out. A peripheral debug write is refused (0
bytes, `initiator-contract`); a debug read transfers 0 bytes, because both registers are write-only.

## Statistics

As every IP (contract C9): one JSON object per instance at the end of the run, carrying the chip
configuration identity. Debug reads change no statistic.

| Name | Counts |
| --- | --- |
| `reads`, `writes` | Accepted register reads and writes |
| `register_reads`, `register_writes` | The same, per register |
| `holes` | Register-less offsets accessed (MAP-06) |
| `undefined_accesses` | Byte, halfword or partial-enable accesses (MAP-03) |
| `blocked_accesses` | Always 0: no simctl behavior awaits clarification |
| `contract_errors` | Accesses that broke the bus contract or K2, and refused debug writes |
| `model_faults` | Internal consistency failures (a VP bug) |
| `cancelled_by_reset` | `PUTC` or `EXIT` stores accepted in the first reset cycle and cancelled by the reset edge |
| `lt_input_skew` | Always 0: no input port |
| `output_records` | Records delivered: `characters` plus `exit_requests` |
| `reset_edges` | Clock edges with reset applied |
| `characters` | `PUTC` stores committed and delivered to the console port |
| `exit_requests` | `EXIT` stores committed and delivered to the exit port |

## Requirements → tests

| Requirement | Tests (`tests/ip/simctl`) |
| --- | --- |
| Section 7 register table | `Construction…`, `Datasheet registers section…` |
| SIM-01 `PUTC`, CORE-13 | `SIM-01, CORE-13: a PUTC store…`, `SIM-01, E6: each PUTC reaches the console…` |
| SIM-01 `EXIT`, CORE-13, closing edge | `SIM-01, CORE-13: EXIT reports…`, `CORE-13, E6: EXIT is reported at its commit edge…` |
| Section 3 access rules, MAP-03, MAP-06 | `Section 3: PUTC and EXIT are write-only…`, `MAP-06, MAP-03…`, `SIM-01, section 3, MAP-03, C1.6…` |
| KSB-04, K2, R4 (admission, reset cancel) | `KSB-04, K2, R4…` (core and LT), `KSB-04: before the first reset edge…` |
| Exit port bound (C8) | `C8: an unbound exit port is refused…` |
| Statistics | `SIM-01, E6…`, `KSB-04, K2, R4…` (LT), `SIM-01, section 3, MAP-03, C1.6…` |

## Open items

None in simctl.
