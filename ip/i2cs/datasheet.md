# I2C slave — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused) · **provisional:** the clock edge on which the
slave acts on the bus (see Provisional edges).

**Specification IDs covered:** section 9 I2C slave register table and external master protocol,
I2CS-01 to I2CS-08, TOP-02 (open drain, wired-AND), TOP-03 (2-flop input synchronisers), section 3
register access rules and memory map ("word only"), MAP-03, MAP-06, RST-01 to RST-03.

## Purpose

An I2C slave with eight 8-bit registers shared between the core and an external I2C master. The
master writes with START, the slave's address with W, a pointer byte, then data bytes, and STOP. It
reads with START, the address with W, the pointer, a repeated START, the address with R, then data
bytes, the last answered with NACK, and STOP. The pointer advances after each data byte and wraps
from 7 to 0. Firmware sees each external write in `STATUS.MASTER_WROTE`, and whether the slave is
in a transaction in `STATUS.ADDRESSED`.

At UT and LT the slave is a device on an I2C master's transaction-level bus (`i2c_device_if`): each
command the master makes is one call that carries the master's bit timing. The view turns the call
into the master's SCL and SDA drive on the clock, runs the slave on it, and answers the master with
what the slave drives on SDA when the master samples it. The pins (`i2cs_scl_*`, `i2cs_sda_*`)
belong to the CX rung.

## Registers

<!-- registers:begin -->
Instance `soc.i2cs0`, base 0x20000500, window 256 bytes. Generated from the register bank; do not edit by hand.

| Offset | Register | Access | Reset | Fields | References |
| --- | --- | --- | --- | --- | --- |
| 0x00 | REG0 | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p13-14,I2CS-04,SPEC:3:p3,I2CS-05,I2CS-07 |
| 0x04 | REG1 | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p13-14,I2CS-04,SPEC:3:p3,I2CS-05,I2CS-07 |
| 0x08 | REG2 | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p13-14,I2CS-04,SPEC:3:p3,I2CS-05,I2CS-07 |
| 0x0C | REG3 | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p13-14,I2CS-04,SPEC:3:p3,I2CS-05,I2CS-07 |
| 0x10 | REG4 | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p13-14,I2CS-04,SPEC:3:p3,I2CS-05,I2CS-07 |
| 0x14 | REG5 | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p13-14,I2CS-04,SPEC:3:p3,I2CS-05,I2CS-07 |
| 0x18 | REG6 | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p13-14,I2CS-04,SPEC:3:p3,I2CS-05,I2CS-07 |
| 0x1C | REG7 | RW | 0x00000000 | DATA[7:0] RW | SPEC:9:p13-14,I2CS-04,SPEC:3:p3,I2CS-05,I2CS-07 |
| 0x20 | ADDR | RW | 0x00000042 | ADDRESS[6:0] RW | SPEC:9:p13-14,SPEC:3:p3,I2CS-06 |
| 0x24 | STATUS | mixed | 0x00000000 | MASTER_WROTE[0:0] W1C, ADDRESSED[1:1] RO | SPEC:9:p13-14,SPEC:3:p3,I2CS-08 |
<!-- registers:end -->

Access rules (section 3): every register is a word. Bits above each field read 0 and ignore writes,
so a `REGn` store keeps bits [7:0] and an `ADDR` store bits [6:0]. In `STATUS`, writing 1 to
`MASTER_WROTE` clears it and `ADDRESSED` is read-only. A word access to a register-less offset in
the window reads 0 and ignores a write (MAP-06). The window is word only: a byte, halfword or
partial-enable access is undefined (MAP-03), answers with an error and stores nothing. No store is
refused: `blocked_accesses` stays 0.

## Behavior

A core store in cycle `c` takes effect at edge `c + 1`. The slave sees each line through a 2-flop
synchroniser (TOP-03) and a third flop that detects edges, so a change the master drives in cycle
`c` is acted on at edge `c + 3`. The SDA line is wired-AND (TOP-02): it is low when the master or
the slave pulls it low. On each edge the slave acts on at most one bus event, in the order START,
STOP, SCL rise, SCL fall, and after that edge's core store.

| Event | Effect |
| --- | --- |
| START or repeated START (SDA falls while SCL is high) | `ADDRESSED` clears; the slave waits for an address byte. The address in force for the transaction is `ADDR` as it is on this edge, a core store on this edge included (I2CS-06). A byte not yet complete is discarded (I2CS-07) |
| STOP (SDA rises while SCL is high) | `ADDRESSED` clears and the slave goes idle. A byte not yet complete is discarded (I2CS-07) |
| SCL rise | Receiving: the slave shifts in SDA. After a byte it sent: it takes the master's ACK or NACK |
| SCL fall ending the 8th bit of the address byte | Its own address: `ADDRESSED` sets and the slave pulls SDA low for the ACK. Any other address: no ACK, and the slave ignores the bus until the next START (I2CS-01) |
| SCL fall ending the 8th bit of the pointer byte | Pointer = byte mod 8; ACK (I2CS-05) |
| SCL fall ending the 8th bit of a data byte | `REG[pointer]` = the byte, `MASTER_WROTE` sets, the pointer advances (7 wraps to 0); ACK. A core store to the same register on this edge loses (I2CS-04); a core clear of `MASTER_WROTE` on this edge loses (I2CS-08) |
| SCL fall ending the ACK bit | The slave releases SDA. After the address with R it captures `REG[pointer]`, a core store on this edge included, and drives its bit 7 |
| SCL fall while sending | The slave drives the next bit; after bit 0 it releases SDA for the master's answer |
| SCL fall ending the master's ACK or NACK | The pointer advances. ACK: the slave captures the next register and drives its bit 7. NACK: the slave goes idle until the next START or STOP |

The slave never stretches SCL (I2CS-03). A byte the master writes is stored only after all 8 bits
(I2CS-07). A STOP or START counts as discarding a byte only when at least one bit of it had been
received: the SCL rise the master makes before the condition is not a data bit.

**At the SoC's speeds.** With the I2C master's reset `PRESC` of 62 a quarter-bit is 63 clocks, and
the slave's 3-edge latency is far inside it (I2CS-02). With a quarter of 1 clock (`PRESC` = 0) the
slave is too slow to acknowledge its address in time, as in the reference RTL: the master reads a
NACK.

**Reset.** A reset edge returns every register to its reset value and every flop, synchronisers
included, to its idle value (RST-01, RST-03): `ADDR` = 0x42, nothing driven. `boot_hold` resets and
stops nothing here (RST-02): a transaction runs during it.

## Provisional edges

Spec v1.2 does not name the clock edge on which the slave writes a received byte, sets or clears
`ADDRESSED`, captures the byte it sends, or changes SDA. Nor does it say when an `ADDR` write
between a START and the end of its address byte takes effect: I2CS-06 covers only a write while the
slave is addressed. The point awaits clarification of I2CS-02, I2CS-04, I2CS-06, I2CS-07 and
I2CS-08. Until then, the model acts on the edges of the reference RTL (kit v1.2.2,
`rtl_ref/p4_i2cs/i2cs.sv`), as Behavior describes: each START takes `ADDR` as it is on that edge,
so any later `ADDR` write waits for the next START. Both rungs report this from construction with
the label `PROVISIONAL-I2C-SLAVE-EDGES`. The label goes when the edges are clarified.

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `address_reset` | behavioral | 66 = 0x42 (the generated reset value) | 66 | UT, LT | mirrored | The slave's address after reset, before firmware writes `ADDR` |
| `external_write_wins` | behavioral | true | true | UT, LT | mirrored | Which write a register keeps when the external master and the core write it on the same edge (I2CS-04) |
| `clock_stretch` | behavioral | false | false | UT, LT | mirrored | Whether the slave holds SCL low (I2CS-03) |
| `synchronizer_stages` | behavioral | 2 | 2 | UT, LT | mirrored | The flops each line passes before the slave uses it, so the edge it acts on (TOP-03) |
| `abstraction` | sim | the view's rung | `ut` on the UT view, `lt` on the LT view | UT, LT | model-only | Selects the timing view; never the chip |
| `trace_tx` | sim | false | true, false | UT, LT | model-only | One trace line per bus access; never the chip |

Any other value would need a reviewed variant contract, so it is refused for now. The instance count
and slot are composition facts the platform owns.

Every value is checked once, at end of elaboration, whether it came from a preset, the constructor
or a write during elaboration. A refused value is reported with `kalam/config/refused`, and the
platform stops. Every parameter is then locked.

## Variant behaviors

None: no parameter changes behavior yet.

## Rungs and deviations

| Rung | Timing | Deviation |
| --- | --- | --- |
| LT | Each command's line changes land on the clock edges of the master's quarter protocol (I2CM-07), from the edge the master starts the command on, and the slave acts on them as Behavior says. The answer is what the slave drives at each of the master's samples. Exact to the clock, with two bounds below | `LT-I2C-SLAVE-LATE-LOAD` (see below) |
| UT | No time passes. Each command runs within the master's call, over the master's clocks as steps of this view, so the registers and `STATUS` hold its result when the call returns | `UT-I2C-SLAVE-IN-CALL`: `ADDRESSED` and the bytes are observed only between commands (I2CS-02) |
| Both | | `PROVISIONAL-I2C-SLAVE-EDGES` (Provisional edges) |

Both rungs run the same core, so for the same commands and core accesses they give the same
registers, `STATUS` and answers to the master. The cross-rung test checks this. A view lists a
deviation from the first call that shows it; the provisional label from construction.

**The two LT bounds.**
1. **Another device stretches SCL** during a command the slave takes part in. The bus interface
   gives the slave the master's timing, not other devices' stretches, so the slave's edges in that
   command come early by the stretch. The slave cannot see this, so no report carries it. A bus
   with the I2C slave and the I2C master alone is exact.
2. **`LT-I2C-SLAVE-LATE-LOAD`:** a READ that starts before the slave has captured the byte it sends.
   The answer is computed when the command starts and assumes no core store to that register
   before the capture edge. If one changes the captured byte, the view reports it (error
   `answer-mismatch`, statistic `answer_mismatches`) rather than passing silently, at the first
   access, command or settle that applies the capture edge, the platform's final settle included.
   With the I2C master this cannot happen: the slave captures a byte (quarter − 3) edges before
   the acknowledging command ends, the master starts its next command at least one edge after
   that, and with a quarter below 2 clocks the slave cannot acknowledge its address at all.
   Another master on the same interface that starts a READ on the edge the last command ends can.

A command whose start lies before an edge this view has already applied (a slave initiator far
ahead of the master) has its late line changes applied at the next edge and counted in
`lt_input_skew`, as for every IP.

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` | `tlm_utils::simple_target_socket<…, 32>` | target | `b_transport` and `transport_dbg`; no DMI; offsets 0–0xFF |
| `i2c` | `sc_export<i2c_device_if>` | in | Bind to an I2C master's `bus` port |

`i2c_device_if` (`kalam/ip/i2cm/i2c_bus.hpp`; the I2C master's datasheet, Ports): every call
carries `timing`, the command's bit timing. At LT its `clock` must be this view's period and the
call must name a clock edge; otherwise the view reports a model fault (`bus-timing`) and answers
as a released line. A `quarter` of 0 is refused the same way. The slave answers `write` with its
ACK and `read` with the byte it drives, and never stretches (I2CS-03).

A peripheral debug write is refused (0 bytes, `initiator-contract`); a debug read returns the
register value with no side effect.

## Statistics

As every IP (contract C9): one JSON object per instance at the end of the run, carrying the chip
configuration identity. Debug reads change no statistic.

| Name | Counts |
| --- | --- |
| `reads`, `writes`, `register_reads`, `register_writes` | Accepted accesses, in total and per register |
| `holes`, `undefined_accesses`, `contract_errors`, `model_faults` | As every IP |
| `blocked_accesses` | As every IP; the I2C slave refuses no store, so 0 |
| `cancelled_by_reset`, `lt_input_skew`, `output_records`, `reset_edges` | As every IP; the slave makes no output record |
| `bus_commands` | Calls from the bus, of every kind |
| `starts`, `stops` | Conditions the slave saw |
| `address_matches`, `other_addresses` | Address bytes for this slave (acknowledged) and for another device (I2CS-01) |
| `pointer_bytes` | Pointer bytes (I2CS-05) |
| `bytes_written`, `bytes_sent` | Data bytes the external master wrote; bytes the slave captured to send |
| `master_nacks` | Reads the external master ended with NACK |
| `discarded_bytes` | Bytes cut short by a START or STOP (I2CS-07) |
| `external_write_wins` | Core stores lost to the external master's write on the same edge (I2CS-04) |
| `master_wrote_set_wins` | Core clears of `MASTER_WROTE` lost to a set on the same edge (I2CS-08) |
| `answer_mismatches` | LT only: answers to a READ that differ from the byte the slave captured (`LT-I2C-SLAVE-LATE-LOAD`) |

## Requirements → tests

| Requirement | Tests (`tests/ip/i2cs`) |
| --- | --- |
| Section 9 register table | `Construction…`, `Datasheet registers section…` |
| RST-03 | `RST-03, section 3: reset values…` |
| External master protocol, I2CS-01, I2CS-05 | `I2CS-01, I2CS-02, I2CS-05, I2CS-07, TOP-03: an addressed write…`, `I2CS-01, I2CS-05: a read…`, `I2CS-05: the pointer wraps…`, `I2CS-01: another address…`, `I2CS-01 to I2CS-05, I2CS-08, TOP-03 at LT…`, `Contract 3 cross-rung equivalence…` |
| I2CS-02, TOP-03, the provisional edges | `I2CS-01, I2CS-02, I2CS-05, I2CS-07, TOP-03: an addressed write…`, `I2CS-01, I2CS-05: a read…`, `I2CS-01 to I2CS-05, I2CS-08, TOP-03 at LT…` |
| I2CS-03 | `I2CS-01 to I2CS-05, I2CS-08, TOP-03 at LT…` (no stretch: the master's timing is unchanged), `Parameters…` |
| I2CS-04, I2CS-08 | `I2CS-04, I2CS-08: on the same edge…` |
| I2CS-06 | `I2CS-06: an ADDR write while addressed…` |
| TOP-02 | `TOP-02: the slave sees SDA as the wired-AND…`, `I2CS-01 to I2CS-05, I2CS-08, TOP-03 at LT…` (pull-ups) |
| I2CS-07 | `I2CS-07: a START or STOP before all 8 bits…`, `I2CS-01, I2CS-02, I2CS-05, I2CS-07, TOP-03: an addressed write…` |
| The master's drive (I2CM-07) | `I2CM-07: the master's drive, quarter by quarter…`, `I2CM-07, TOP-03 at LT: with PRESC = 1…`, `LT: a command on another clock…` |
| Section 3, MAP-03, MAP-06 | `Section 3, MAP-03, MAP-06: RO bits ignore writes…` |
| RST-01, RST-02 | `RST-01, RST-02: reset ends a transaction…` |
| K2 | `K2: accesses before the first reset edge…` |
| Closed form (contract 3), the answer | `Contract 3: advance_idle(n) equals n steps…`, `predict: …` |
| LT bound 2 | `LT-I2C-SLAVE-LATE-LOAD: a READ that starts before…` |
| Parameters (C5) | `Parameters: an unsupported value of each slave parameter…` |

## Open items

Each point awaits clarification of the named requirement.

1. **The edge on which the slave acts, and when it takes `ADDR`** (I2CS-02, I2CS-04, I2CS-06,
   I2CS-07, I2CS-08). The model follows the reference RTL (Provisional edges) until it is
   clarified.
