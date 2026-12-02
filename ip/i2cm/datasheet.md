# I2C master — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2, with I2CM-03 and I2CM-07 as
the reference RTL's description states them (Clarifications) · rungs implemented: UT, LT (CX: not
implemented; `abstraction = cx` is refused).

**Specification IDs covered:** section 9 I2C master register table, I2CM-01 to I2CM-07, section 3
register access rules and memory map ("word only"), MAP-03, MAP-06, KSB-04 (bus access admission),
RST-01 to RST-03.

## Purpose

A command-driven I2C master. Firmware issues one bus operation per `CMD` store: START (or a
repeated START), STOP, WRITE of the byte in `TXDATA` with the slave's ACK in `STATUS.ACK_ERR`, or
READ of one byte into `RXDATA`, answered with ACK or, with `NACK`, a NACK (I2CM-01). The SCL period
is T = 4 × (`PRESC` + 1) clocks (I2CM-07). Firmware reads `ACK_ERR` after BUSY = 0.

At UT and LT the I2C bus is a transaction. Every device on it binds to the one bus port and sees
each command as one call. The lines are wired-AND, so the view combines the devices' answers. The
pins (`i2cm_scl_*`, `i2cm_sda_*`, open-drain driving, the input synchronisers) belong to the CX
rung.

## Registers

<!-- registers:begin -->
Instance `soc.i2cm0`, base 0x20000400, window 256 bytes. Generated from the register bank; do not edit by hand.

| Offset | Register | Access | Reset | Fields | References |
| --- | --- | --- | --- | --- | --- |
| 0x00 | CTRL | RW | 0x00000000 | EN[0:0] RW | SPEC:9:p12-13,SPEC:3:p3,I2CM-06 |
| 0x04 | PRESC | RW | 0x0000003E | PRESCALER[11:0] RW | SPEC:9:p12-13,SPEC:3:p3,I2CM-06 |
| 0x08 | CMD | WO | none (no storage) | START[0:0] WO, STOP[1:1] WO, WRITE[2:2] WO, READ[3:3] WO, NACK[4:4] WO | SPEC:9:p12-13,I2CM-04,SPEC:3:p3,I2CM-05,I2CM-07 |
| 0x0C | TXDATA | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p12-13,SPEC:3:p3,I2CM-06 |
| 0x10 | RXDATA | RO | 0x00000000 | DATA[7:0] RO | SPEC:9:p12-13,SPEC:3:p3 |
| 0x14 | STATUS | RO | 0x00000000 | BUSY[0:0] RO, ACK_ERR[1:1] RO, BUS_ACTIVE[2:2] RO | SPEC:9:p12-13,I2CM-03,I2CM-04,SPEC:3:p3 |
<!-- registers:end -->

Access rules (section 3): a `CMD` read returns 0. A write to `RXDATA` or `STATUS` is ignored and has
no side effect. A word access to a register-less offset in the window reads 0 and ignores a write
(MAP-06). The window is word only: a byte, halfword or partial-enable access is undefined (MAP-03),
answers with an error and starts nothing. Bits above each field read 0 and ignore writes; in `CMD`
they are ignored when the command is decoded.

## Behavior

A store in cycle `c` takes effect at edge `c + 1`. "While BUSY = 1" means BUSY as a read in cycle
`c` would return it, so a store whose edge is the completion edge is still ignored.

| Event | Effect |
| --- | --- |
| `CMD` store of 0x01 (START), 0x02 (STOP), 0x04 (WRITE), 0x08 (READ) or 0x18 (READ with NACK), `EN = 1`, not busy | At edge `s = c + 1`: BUSY rises (reads 1 from the next instruction, I2CM-04) and one command record goes to every device. The command lasts its Durations (I2CM-07). A WRITE sends `TXDATA` as it is at `s` (I2CM-06). A START also clears `ACK_ERR` and sets `BUS_ACTIVE` at `s` (I2CM-03) |
| The same, after a NACK (`ACK_ERR = 1`) | The same: a WRITE or READ runs (I2CM-03, I2CM-05). A READ leaves `ACK_ERR` at 1; a WRITE loads it from its own ACK |
| `CMD` store of any other value (none, several command bits, or `NACK` without `READ`) | Ignored (I2CM-05) |
| `CMD` store, `EN = 0` | Ignored (I2CM-05) |
| `CMD` store while busy | Ignored (I2CM-04) |
| `CTRL` or `PRESC` store while busy | Ignored (I2CM-06) |
| `TXDATA` store | Accepted, also while busy (I2CM-06) |
| ACK sample edge of a WRITE: the edge that starts quarter 2 of its ACK bit, 2 × (`PRESC` + 1) clocks before its completion edge, after any stretch or synchroniser wait | `ACK_ERR` loads the ACK (I2CM-03): 1 when nobody acknowledged (counted in `nacked_writes`), 0 when a device did |
| Completion edge | BUSY falls. STOP clears `BUS_ACTIVE`; a READ loads `RXDATA` |

No store is refused: `blocked_accesses` stays 0.

**Durations (I2CM-07).** Each bit is T = 4 × (`PRESC` + 1) clocks: START and STOP are one bit,
WRITE and READ nine (8 data bits and the ACK). With `PRESC` ≥ 2 nothing is added. With `PRESC` < 2,
outside every I2C speed mode, the master's own release of SCL has not passed its 2-flop
synchroniser when quarter 1 ends, so every bit takes (2 − `PRESC`) clocks longer: a WRITE at
`PRESC` = 0 takes 9 × (4 + 2) = 54 clocks. Each bit a slave stretches takes its stretch plus 2
clocks longer.

**Clock stretching (I2CM-02).** The devices answer a WRITE or READ when it starts, and each answer
carries a stretch for each of the nine bits. In each bit the longest stretch wins (SCL is wired-AND).
Each stretched bit adds its stretch, rounded up to whole clocks, and the synchroniser's 2 clocks;
the sum is added on the first edge after the start. START and STOP are never stretched: the
transaction-level interface has no stretch for them.

**Wired-AND bus.** A WRITE is acknowledged when any device acknowledges it. A READ returns the AND
of every device's byte; a device that is not sending returns 0xFF (SDA released). With no device on
the bus a WRITE is not acknowledged and a READ returns 0xFF.

**Commands without START.** I2CM-05 names the only commands that are ignored, so a WRITE or READ
with no START before it, and a STOP while the bus is idle, run like any other command. `BUS_ACTIVE`
then stays as it was (a STOP clears it).

**Reset.** A reset edge returns every register to its reset value (RST-01, RST-03), clears
`BUS_ACTIVE` and ends a command in progress without completing it (`aborted_by_reset`). The
devices are not told. A `CMD` store accepted in the first reset cycle is cancelled by the reset
edge (contract R4) and never reaches a device. `boot_hold` resets and stops nothing here (RST-02):
a command started before it completes during it.

## Clarifications

Spec v1.2 governs. Where it does not name a cycle or a case, the model follows the reference RTL's
description of this block (kit v1.2.2, `rtl_ref/p3_i2cm/spec.md`, section 4), which states each
point below. None of them is a provisional choice, so no report carries a label for them.

| Topic | As implemented | Spec v1.2 |
| --- | --- | --- |
| When `ACK_ERR` and `BUS_ACTIVE` change (I2CM-03, I2CM-04) | START clears `ACK_ERR` and sets `BUS_ACTIVE` on the edge BUSY rises. STOP clears `BUS_ACTIVE` with BUSY on its completion edge. A WRITE loads `ACK_ERR` on the edge that starts quarter 2 of its ACK bit, two quarters before BUSY falls | Does not name the cycle; consistent |
| A WRITE or READ after a NACK (I2CM-03, I2CM-05) | It runs: `ACK_ERR = 1` is not an ignored-command condition. "Wait for firmware" means the master does nothing on its own; `ACK_ERR` stays 1 until the next START or until a WRITE loads it (Open items 1) | `ACK_ERR`: "slave did not acknowledge the last WRITE (cleared by the next START)"; consistent |
| Durations (I2CM-07) | With `PRESC` ≥ 2, START and STOP take T and WRITE and READ 9T, plus, for each bit a slave stretches, the stretch and 2 clocks. With `PRESC` < 2 each bit takes (2 − `PRESC`) clocks longer | "plus any time a slave stretches the clock and up to 3 clocks of input-synchroniser latency". With `PRESC` < 2 a WRITE or READ exceeds that bound by up to 15 clocks; the model follows the reference RTL's description, which proposes new I2CM-07 wording |

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `presc_reset` | behavioral | 62 (the generated reset value) | 62 | UT, LT | mirrored | `PRESC` after reset, so the SCL rate firmware gets before it writes `PRESC` |
| `clock_stretch` | behavioral | true | true | UT, LT | mirrored | Whether the master waits while a slave holds SCL low (I2CM-02) |
| `abstraction` | sim | the view's rung | `ut` on the UT view, `lt` on the LT view | UT, LT | model-only | Selects the timing view; never the chip |
| `trace_tx` | sim | false | true, false | UT, LT | model-only | One trace line per bus access; never the chip |

Another `PRESC` reset value, or a master that does not wait for a stretch, would need a reviewed
variant contract (`regmap.yaml`: `requires_separate_reviewed_variant_contract`), so both are
refused for now. The instance count and slot are composition facts the platform owns.

Every value is checked once, at end of elaboration, whether it came from a preset, the constructor
or a write during elaboration. A refused value is reported with `kalam/config/refused`, and the
platform stops. Every parameter is then locked.

## Variant behaviors

None: no parameter changes behavior yet. Every `PRESC` value is legal, including 0 (T = 4 clocks, and
each bit 2 clocks longer: Durations).

## Rungs and deviations

| Rung | Timing | Deviation |
| --- | --- | --- |
| LT | A command lasts its Durations (I2CM-07) in clocks of the configured period, from the edge after the store. Exact to the clock for every `PRESC` and every stretch the devices report | `LT-I2C-BYTE-REPLY`: the devices answer a whole byte, its ACK and the stretch of each of its bits when the WRITE or READ starts; SDA and SCL are not sampled bit by bit |
| UT | No time passes. A command completes within its `CMD` store's `b_transport`, and a stretch takes no time. `busy_cycles` and `stretch_cycles` read `"n/a (UT)"` | `UT-COMMAND-INSTANT`: BUSY is never observed, and `STATUS` and `RXDATA` hold the command's result at the next access (I2CM-04, I2CM-07) |

Both rungs run the same core, so for the same stores and device answers they give the same
`STATUS`, `RXDATA`, access responses and bus events. The cross-rung test checks this, including
the WRITE and READ after a NACK. A view lists a deviation from the first access that shows it; one
no access has reached lists none.

**LT and a decoupled initiator.** An initiator ahead of kernel time may reach the completion edge in
one access. The devices are called for the start edge first, with a `delay` naming that edge, and
their combined answer is recorded at that time; the next edge samples the stretch, the ACK sample
edge the ACK, and the completion edge the byte. No answer arrives late (`lt_input_skew` stays 0).

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` | `tlm_utils::simple_target_socket<…, 32>` | target | `b_transport` and `transport_dbg`; no DMI; offsets 0–0xFF |
| `bus` | `sc_port<i2c_device_if, 0>` (zero or more) | out | Every device on the I2C bus. Unbound means the bus is empty |

`i2c_device_if` (`kalam/ip/i2cm/i2c_bus.hpp`):
- `start(delay, timing)`, `stop(delay, timing)`: a START (or repeated START) or a STOP at
  now + delay.
- `write(byte, delay, timing)`: the master sends `byte` starting at now + delay. Returns `ack` and
  `stretch`: for each of the nine bits (`ack_bit` = 8 last), how long the device holds SCL low
  beyond the master's own clock; zero for a bit it does not stretch.
- `read(master_nack, delay, timing)`: the master reads a byte starting at now + delay and answers
  it with a NACK when `master_nack` is set. Returns the `data` the device drives (0xFF when it is
  not sending) and its `stretch` per bit.
- `timing` is the command's bit timing, so a device can place each line change on the master's
  clock: `clock` (the master's period at LT; zero at UT), `quarter` (`PRESC` + 1 clocks, latched
  when the command starts), `q1_wait` (the clocks quarter 1 waits in every bit: 2 − `PRESC` when
  `PRESC` < 2, otherwise 0) and `sync` (the 2 flops of the master's input synchronisers). Every
  device gets the same timing for one command. A device that answers bytes only ignores it.

A peripheral debug write is refused (0 bytes, `initiator-contract`); a debug read returns the
register value with no side effect.

## Statistics

As every IP (contract C9): one JSON object per instance at the end of the run, carrying the chip
configuration identity. Debug reads change no statistic.

| Name | Counts |
| --- | --- |
| `reads`, `writes`, `register_reads`, `register_writes` | Accepted accesses, in total and per register |
| `holes`, `undefined_accesses`, `contract_errors`, `model_faults` | As every IP |
| `blocked_accesses` | As every IP; the I2C master refuses no store, so 0 |
| `cancelled_by_reset` | Stores accepted in the first reset cycle and cancelled by the reset edge |
| `lt_input_skew` | Answers recorded after their sampling edge; 0 by construction |
| `output_records`, `reset_edges` | As every IP |
| `starts`, `stops`, `byte_writes`, `byte_reads` | Commands started, by kind |
| `completed` | Commands that reached their completion edge |
| `nacked_writes` | WRITEs nobody acknowledged (each sets `ACK_ERR`) |
| `busy_cycles` | Clocks applied with a command in progress, stretches and synchroniser waits included. LT only: `"n/a (UT)"` at UT, where no time passes (contract C3, C9) |
| `stretch_cycles` | Clocks added by clock stretching, the 2 synchroniser clocks of each stretched bit included. LT only: `"n/a (UT)"` at UT |
| `cmd_ignored_disabled` | `CMD` stores ignored because `EN = 0` (I2CM-05) |
| `cmd_ignored_busy` | `CMD` stores ignored while busy (I2CM-04) |
| `cmd_ignored_illegal` | `CMD` stores ignored because the value is not a command (I2CM-05) |
| `config_ignored_busy` | `CTRL` or `PRESC` stores ignored while busy (I2CM-06) |
| `aborted_by_reset` | Commands ended by a reset edge |
| `saturated_stretches` | Commands whose stretching, synchroniser clocks included, exceeds 2^23 − 1 clocks; shortened to that and reported with `stretch-saturated`. Any stretch up to `sc_max_time()` in every bit is converted without overflow |

## Requirements → tests

| Requirement | Tests (`tests/ip/i2cm`, `tests/devices/i2c_regs`) |
| --- | --- |
| Section 9 register table | `Construction…`, `Datasheet registers section…` |
| RST-03 | `RST-03, section 3: reset values…` |
| I2CM-01 | `I2CM-01, I2CM-04, I2CM-07: START, WRITE, READ with NACK and STOP…`, `I2CM-01, I2CM-05: a repeated START…`, `I2CM-01, I2CM-03, I2CM-07: with no device on the bus…` (LT), register device `I2CS-01, I2CS-05, ADR 9…` |
| I2CM-02 | `I2CM-02, I2CM-07: the clocks a slave's stretching adds…`, `I2CM-01, I2CM-02, I2CM-04, I2CM-07, E6, R2…` (LT), `I2CM-02, I2CM-07: a stretch whose clocks…` (LT), register device `I2CM-02, I2CM-07: at LT the device's 200 ns stretch…` |
| When `ACK_ERR` and `BUS_ACTIVE` change (Clarifications) | `I2CM-03, I2CM-04: START clears ACK_ERR…`, `I2CM-01, I2CM-03, I2CM-07: with no device on the bus…` (LT), `I2CM-03, I2CM-05: after a NACK a READ and a WRITE run…` (LT), `Contract 3: advance_idle(n)…` |
| The bit timing each device gets (Ports) | `I2CM-07: every device gets each command's bit timing…`, I2C slave `I2CS-01 to I2CS-05, I2CS-08, TOP-03 at LT…` |
| No provisional or latency label | `I2CM-03, I2CM-07 as the reference RTL describes them: no report…` |
| I2CM-03 | `I2CM-03, I2CM-05: a NACK sets ACK_ERR; a WRITE or READ after it runs…`, `I2CM-03, I2CM-05: after a NACK a READ and a WRITE run…` (LT), `I2CM-03, I2CM-05, UT-COMMAND-INSTANT…`, `Contract 3 cross-rung equivalence…` |
| I2CM-04 | `I2CM-04, I2CM-06: CMD, CTRL and PRESC writes while BUSY = 1…`, `I2CM-02, I2CM-04, E6: a decoupled CPU's commands…` (LT) |
| I2CM-05 | `I2CM-05: CMD is ignored while EN = 0…`, `I2CM-01, I2CM-05: a repeated START…` |
| I2CM-06 | `I2CM-04, I2CM-06: …TXDATA is accepted and sampled when the next WRITE starts` |
| I2CM-07 | `I2CM-07: T = 4 x (PRESC + 1) clocks…`, `I2CM-07: with PRESC < 2 every bit…`, `I2CM-01, I2CM-04, I2CM-07…`, `I2CM-01, I2CM-03, I2CM-07: with no device on the bus…` (LT), `I2CM-01, I2CM-02, I2CM-04, I2CM-07, E6, R2…` (LT) |
| Section 3, MAP-03, MAP-06 | `Section 3, MAP-03, MAP-06: RO writes are ignored…` |
| RST-01, RST-02, R4 | `RST-01, RST-02, R4: reset ends a command…` |
| K2 | `K2: accesses before the first reset edge…` |
| Closed form (contract 3) | `Contract 3: advance_idle(n) equals n steps…` |
| Parameters (C5) | `C5: unsupported presc_reset and clock_stretch are refused…` |

## Open items

Each point awaits clarification of the named requirement.

1. **`ACK_ERR` after an acknowledged WRITE that follows a NACK (I2CM-03).** The reference RTL's
   description says `ACK_ERR` stays 1 until the next START, and also that a WRITE loads `ACK_ERR`;
   Spec v1.2 defines it as "slave did not acknowledge the last WRITE". The model loads it, so an
   acknowledged WRITE after a NACK reads 0, as the reference RTL (`rtl_ref/p3_i2cm/i2cm.sv`) does.
2. **`PRESC` < 2 where the proposed I2CM-07 text and the reference RTL differ (I2CM-07).** The
   model follows the text: every bit takes (2 − `PRESC`) clocks longer. In the reference RTL the wait happens only
   when the master's own release of SCL has to pass the synchroniser, so a command issued while
   SCL is already released (after reset or a STOP) has no wait in its first bit, and in a stretched
   bit the wait overlaps the stretch. The model can be up to (2 − `PRESC`) clocks per such bit
   longer than the RTL. This is outside every I2C speed mode.
