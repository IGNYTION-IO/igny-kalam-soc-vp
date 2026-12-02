# Counters — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.1 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused).

**Specification IDs covered:** section 7 counters register table, CNT-01 to CNT-06, CORE-11,
CORE-13, RST-01, RST-02, section 3 register access rules, MAP-03, MAP-06, KSB-03 (read side effect
at the closing edge), KSB-04 (bus access admission).

## Purpose

Two 64-bit counters. `CYCLE` counts every clock while the core is out of reset and `boot_hold`,
halted clocks included. `INSTRET` counts retired instructions; a halting instruction does not
retire. Reading a `_LO` register latches the high half of the same value, so a `_LO` read followed
by its `_HI` read is one consistent 64-bit value, even when the low half overflows between them.

## Registers

<!-- registers:begin -->
Instance `soc.cnt0`, base 0x20000100, window 256 bytes. Generated from the register bank; do not edit by hand.

| Offset | Register | Access | Reset | Fields | References |
| --- | --- | --- | --- | --- | --- |
| 0x00 | CYCLE_LO | RO | 0x00000000 | DATA[31:0] RO | SPEC:7:p9-10,CNT-01,CNT-02,CNT-03,KSB-03,RST-02,SPEC:3:p3,CNT-04,CNT-05,CNT-06 |
| 0x04 | CYCLE_HI | RO | 0x00000000 | DATA[31:0] RO | SPEC:7:p9-10,CNT-01,CNT-02,CNT-03,KSB-03,RST-02,SPEC:3:p3,CNT-04,CNT-05,CNT-06 |
| 0x08 | INSTRET_LO | RO | 0x00000000 | DATA[31:0] RO | SPEC:7:p9-10,CNT-01,CNT-02,CNT-03,KSB-03,RST-02,SPEC:3:p3,CNT-04,CNT-05,CNT-06 |
| 0x0C | INSTRET_HI | RO | 0x00000000 | DATA[31:0] RO | SPEC:7:p9-10,CNT-01,CNT-02,CNT-03,KSB-03,RST-02,SPEC:3:p3,CNT-04,CNT-05,CNT-06 |
<!-- registers:end -->

Access rules (section 3): every register is RO. A write is ignored, succeeds, and has no read
side effect: writing `CYCLE_LO` does not latch the high half. A word access to a register-less
offset in the window reads 0 and ignores a write (MAP-06); a byte, halfword or partial-enable
access is undefined (MAP-03) and answers with an error.

**Timing of a `_LO` read (CNT-06).** The value returned is the counter at the start of the reading
clock, before that clock's increment. The high half of that same value is latched on the clock's
closing edge (KSB-03). A `_HI` read returns the last latched half; before any `_LO` read since
reset it returns 0 (CNT-04).

**Reset and `boot_hold`.** Reset (RST-01) sets both counters and both latched halves to 0
(CNT-04). While `boot_hold` is applied (RST-02), both counters are held at 0 and do not count; they
start on the first clock the core runs (CNT-05). A retirement reported under `boot_hold` loses to
the hold.

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `high_half_latch` | behavioral | true | true | UT, LT | mirrored | Reading `_LO` latches the high half, so `_LO` then `_HI` is one 64-bit value (CNT-03, CNT-06) |
| `abstraction` | sim | the view's rung | `ut` on the UT view, `lt` on the LT view | UT, LT | model-only | Selects the timing view; never the chip |
| `trace_tx` | sim | false | true, false | UT, LT | model-only | One trace line per bus access; never the chip |

Every value is checked once, at end of elaboration, whether it came from a preset, the constructor
or a write during elaboration. A refused value is reported with `kalam/config/refused`, and the
platform stops. Every parameter is then locked: a later write through CCI fails and changes
nothing.

## Variant behaviors

None. Every parameter allows only its specified value, so no non-default behavior exists to define.

## Rungs and deviations

| ID | Rung | What differs | SPEC IDs | Trigger (reported once per run) |
| --- | --- | --- | --- | --- |
| `UT-CYCLE-IS-INSTRET` | UT | UT has no clock: `CYCLE` counts retired instructions, so halted and stalled clocks are not counted | CNT-01, CORE-13 | First successful `CYCLE_LO` or `CYCLE_HI` read at UT |

**LT.** Every access belongs to the cycle of its annotated time. `CYCLE` counts every edge whose
control snapshot `ctrl(k−1)` is running; `INSTRET` counts each edge whose snapshot carries the
retirement intent of the instruction that closes that cycle. `settle` at the edge that closes an
EXIT store shows both of that edge's increments (CORE-13).

**UT.** Reset and `boot_hold` are platform calls. The platform reports retirements with
`retired(n)`; bus accesses count nothing. `INSTRET` is the same as at LT for the same retirements.
A `retired(n)` call before the first reset or while `boot_hold` is applied is a platform defect: it
counts nothing and raises `model-fault` (`retirement-outside-run`).

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` | `tlm_utils::simple_target_socket<…, 32>` | target | `b_transport` and `transport_dbg`; no DMI; offsets 0–0xFF |
| control frame (LT) | `control_frame&`, constructor argument | in | Synchronised `rst_n`, `boot_hold` and the retirement intent per cycle, shared with every observer |
| `retired(n)` (UT) | member function | in | n instructions retired (agreement A5) |

The counters drive no device-visible output. A peripheral debug write is refused (0 bytes). A
debug read has no side effect (it latches nothing) and transfers 0 bytes for a hole, before reset,
or for a `_HI` read that is BLOCKED (below).

## Statistics

All counts are events, written as one JSON object per instance at the end of the run. Each record
also carries the chip configuration the platform supplied: `config` (`spec-default`, or
`variant <first 8 hex digits>`), the generated `label`, and the full `config_sha256`. A view
given no well-formed identity refuses it at end of elaboration and reports `config` as
`unidentified`, never as `spec-default`. Debug reads change no statistic.

| Name | Counts |
| --- | --- |
| `reads`, `writes` | Accepted register reads and writes (writes are ignored, but counted) |
| `register_reads`, `register_writes` | The same, per register |
| `holes` | Register-less offsets accessed (MAP-06) |
| `undefined_accesses` | Byte, halfword or partial-enable accesses (MAP-03) |
| `blocked_accesses` | `_HI` reads BLOCKED on CNT-05 (Open items) |
| `contract_errors` | Accesses that broke the bus contract |
| `model_faults` | Internal consistency failures, and retirements reported outside a run at UT |
| `cancelled_by_reset` | Accesses accepted in the first reset cycle and cancelled by the reset edge |
| `lt_input_skew` | Always 0: the counters have no input port |
| `output_records` | Always 0: the counters drive no output |
| `reset_edges` | Clock edges with reset applied |

## Requirements → tests

| Requirement | Tests (`tests/ip/counters`) |
| --- | --- |
| Section 7 register table, CNT-04, RST-01 | `T1 CNT-04…`, `Datasheet registers section…`, `T11 CNT-05 conditional half is cleared by rst_n…` |
| CNT-01, CNT-02, CORE-11, CORE-13 | `T2 CNT-01, CNT-02…`, `LT CNT-01, CNT-02…`, `T12 EXIT, CORE-13…` |
| CNT-03, CNT-06, KSB-03 | `T3 CNT-06, CNT-03…`, `T3 CNT-03: each counter has its own latch` |
| CNT-05, RST-02 | `T11 R8 f, CNT-05, RST-02…` |
| Section 3 access rules, MAP-03, MAP-06 | `T4 section 3…`, `T4 MAP-06 and MAP-03…`, `C1.5' CNT-05 over TLM…` |
| Debug reads have no side effect (C1.6) | `T4 C1.6…` |
| Reset cancels a pending latch (Trace G′, R8 d) | `T11 R8 d / Trace G'…` |
| CNT-05 latched halves kept BLOCKED and narrow (R8 h) | `T11 R8 h…` (both cases), `C1.5' CNT-05 over TLM…`, `UT CNT-05…` |
| Closed form equals edge-by-edge stepping | `T10 advance_idle(n)…` |
| UT abstraction and its deviation | `T10 UT source…`, `UT A5…`, `UT-CYCLE-IS-INSTRET is reported once…`, `T7 UT vs LT…`, `UT: a retirement before reset…` |
| Parameters checked and locked at end of elaboration | `T8 high_half_latch = false…`, `T8 C5.5…` |
| Statistics and configuration identity | `T9 statistics…` |

## Open items

**The latched halves under `boot_hold` (CNT-05).** This point awaits clarification of CNT-05.
CNT-05 clears "both counters" while `boot_hold` is applied, and CNT-04 zeroes the latched halves at
reset; the specification does not say whether `boot_hold` also clears the latched halves. So a
`_HI` read is BLOCKED when its half was latched since the last reset and a `boot_hold` period has
applied since, with no new `_LO` read after it. Such a read answers `TLM_GENERIC_ERROR_RESPONSE`,
typed status `blocked` with the register bank's conditional ID `Q-CNT05`, an error diagnostic
`blocked`, and changes nothing. Every other read is specified: a half never latched since reset
reads 0 either way, and a fresh `_LO` read makes the following `_HI` read specified again. Firmware
that reads `_LO` and then `_HI` never meets this case.
