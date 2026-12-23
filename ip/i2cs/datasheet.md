# I2C slave — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2.1 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused).

**Specification IDs covered:** section 9 I2C slave register table and external master protocol,
I2CS-01 to I2CS-09, TOP-02 (open drain, wired-AND), TOP-03 (2-flop input synchronisers), section 3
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
STOP, SCL rise, SCL fall, and after that edge's core store (I2CS-09).

| Event | Effect |
| --- | --- |
| START or repeated START (SDA falls while SCL is high) | `ADDRESSED` clears and SDA is released (I2CS-09); the slave waits for an address byte. The address in force for the transaction is `ADDR` as it is on this edge, a core store on this edge included; a later store waits for the next START (I2CS-06, I2CS-09). A byte not yet complete is discarded (I2CS-07) |
| STOP (SDA rises while SCL is high) | `ADDRESSED` clears, SDA is released (I2CS-09) and the slave goes idle. A byte not yet complete is discarded (I2CS-07) |
| SCL rise | Receiving: the slave shifts in SDA. After a byte it sent: it takes the master's ACK or NACK |
| SCL fall ending the 8th bit of the address byte | Its own address: `ADDRESSED` sets and the slave pulls SDA low for the ACK. Any other address: no ACK, and the slave ignores the bus until the next START (I2CS-01) |
| SCL fall ending the 8th bit of the pointer byte | Pointer = byte mod 8; ACK (I2CS-05) |
| SCL fall ending the 8th bit of a data byte | `REG[pointer]` = the byte, `MASTER_WROTE` sets, the pointer advances (7 wraps to 0); ACK. A core store to the same register on this edge loses (I2CS-04); a core clear of `MASTER_WROTE` on this edge loses (I2CS-08) |
| SCL fall ending the ACK bit | The slave releases SDA. After the address with R it captures `REG[pointer]`, a core store on this edge included, and drives its bit 7 |
| SCL fall while sending | The slave drives the next bit; after bit 0 it releases SDA for the master's answer |
| SCL fall ending the master's ACK or NACK | The pointer advances; this edge is provisional (below). ACK: the slave captures the next register and drives its bit 7. NACK: the slave goes idle until the next START or STOP |

The slave never stretches SCL (I2CS-03). A byte the master writes is stored only after all 8 bits
(I2CS-07). A STOP or START counts as discarding a byte only when at least one bit of it had been
received: the SCL rise the master makes before the condition is not a data bit.

**At the SoC's speeds.** With the I2C master's reset `PRESC` of 62 a quarter-bit is 63 clocks, and
the slave's 3-edge latency is far inside it (I2CS-02). With a quarter of 1 clock (`PRESC` = 0) the
slave is too slow to acknowledge its address in time: the master reads a NACK.

**Reset.** A reset edge returns every register to its reset value and every flop, synchronisers
included, to its idle value (RST-01, RST-03): `ADDR` = 0x42, nothing driven. `boot_hold` resets and
stops nothing here (RST-02): a transaction runs during it.

**Reset of the master.** The master lets go of both lines on its reset edge, in the middle of a
command too (`release`). The slave then sees two lines that go high, and nothing more of that
command. What was answered for a sample that the master would use on a later edge is not compared
with the pin. The sample for the reset edge itself was taken before the reset, so it still is. This
is an event on the bus and does not reset the slave: its registers and state stay, a byte already
received included, and if SDA rises while SCL is high it sees a STOP, as on the wires. A slave that is
reset on the same edge, as on the chip, starts again from an idle bus.

## Provisional edge

`PROVISIONAL-I2C-SLAVE-READ-POINTER`, at UT and LT, in every report from construction on. Section 9
advances the pointer after each data byte. I2CS-09 names the edge for a byte the master writes, not
for one it reads. Until that is clarified the slave follows the reference RTL (kit v1.3.0): after a
byte it sent, the pointer advances on the edge that acts on the SCL fall ending the master's ACK or
NACK, the edge on which I2CS-09 captures the next byte.

Only a master that makes a START or a STOP before that fall can tell: the pointer is then unchanged,
and a read after a repeated START gets the same register again. The I2C master here always ends the
bit. The other edges in the table above follow I2CS-09.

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
| Both | | `PROVISIONAL-I2C-SLAVE-READ-POINTER` (Provisional edge) |
| LT | Each command's line changes land on the clock edges of the master's quarter protocol (I2CM-07), from the edge the master starts the command on, and the slave acts on them as Behavior says. The answer is what the slave drives at each of the master's samples. Exact to the clock, with the bounds below | `LT-I2C-SLAVE-ANSWER-AT-START`, `LT-I2C-SLAVE-LATE-LOAD` (see below) |
| UT | No time passes. Each command runs within the master's call, over the master's clocks as steps of this view, so the registers and `STATUS` hold its result when the call returns | `UT-I2C-SLAVE-IN-CALL`: `ADDRESSED` and the bytes are observed only between commands (I2CS-02) |

Both rungs run the same core, so for the same commands and core accesses they give the same
registers, `STATUS` and answers to the master. The cross-rung test checks this. A view lists the
provisional edge from construction, and any other deviation from the first call that shows it.

**The LT bounds.**
1. **Another device stretches SCL** during a command the slave takes part in. The bus interface
   gives the slave the master's timing, not other devices' stretches, so the slave's edges in that
   command come early by the clocks the stretch adds. The slave cannot see this, so no report
   carries it. A bus with the I2C slave and the I2C master alone is exact.
2. **`LT-I2C-SLAVE-ANSWER-AT-START`:** a command is one call, answered when it starts. The answer (a
   WRITE's ACK, a READ's 8 bits) is what SDA carries at the master's samples, with every reset
   published by then. A reset published later, or a core write that changes a byte not yet
   captured, can make the slave drive something else. The view records what the slave does drive
   and compares it with each bit of the answer. A difference is one model fault for the command,
   `answer-mismatch`, at the first sample that differs, and one `answer_mismatches`. It is
   reported at the first access, command or settle that applies the edge on which the master uses
   the sample, 3 edges after it (TOP-03), the platform's final settle included.
3. **`LT-I2C-SLAVE-LATE-LOAD`:** of those, a READ that starts before the slave has captured the byte
   it sends, so that a core write can still change it. With the I2C master this cannot happen: the
   slave captures a byte (quarter − 3) edges before the acknowledging command ends, the master
   starts its next command at least one edge after that, and with a quarter below 2 clocks the
   slave cannot acknowledge its address at all. Another master on the same interface that starts a
   READ on the edge the last command ends can.

A command whose start lies before an edge this view has already applied (a slave initiator far
ahead of the master) has its late line changes applied at the next edge and counted in
`lt_input_skew`, as for every IP.

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` | `tlm_utils::simple_target_socket<…, 32>` | target | `b_transport` and `transport_dbg`; no DMI; offsets 0–0xFF |
| `i2c` | `sc_export<i2c_device_if>` | in | Bind to an I2C master's `bus` port |

`i2c_device_if` (`kalam/ip/i2cm/i2c_bus.hpp`; the I2C master's datasheet, Ports): the call for a
command carries `timing`, its bit timing. At LT its `clock` must be this view's period and the call
must name a clock edge; otherwise the view reports a model fault (`bus-timing`) and answers as a
released line. A `quarter` of 0 is refused the same way, and so is a `release` off a clock edge. The
slave answers `write` with its ACK and `read` with the byte it drives, and never stretches
(I2CS-03).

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
| `answer_mismatches` | LT only: answers to a WRITE or READ that differ from what the slave then drove (`LT-I2C-SLAVE-ANSWER-AT-START`); each is also one of `model_faults` |

## Requirements → tests

| Requirement | Tests (`tests/ip/i2cs`) |
| --- | --- |
| Section 9 register table | `Construction…`, `Datasheet registers section…` |
| RST-03 | `RST-03, section 3: reset values…` |
| External master protocol, I2CS-01, I2CS-05 | `I2CS-01, I2CS-02, I2CS-05, I2CS-07, TOP-03: an addressed write…`, `I2CS-01, I2CS-05: a read…`, `I2CS-05: the pointer wraps…`, `I2CS-01: another address…`, `I2CS-01 to I2CS-05, I2CS-08, I2CS-09, TOP-03 at LT…`, `Contract 3 cross-rung equivalence…` |
| I2CS-02, I2CS-09, TOP-03 | `I2CS-01, I2CS-02, I2CS-05, I2CS-07, TOP-03: an addressed write…`, `I2CS-01, I2CS-05: a read…`, `I2CS-01 to I2CS-05, I2CS-08, I2CS-09, TOP-03 at LT…` |
| I2CS-03 | `I2CS-01 to I2CS-05, I2CS-08, I2CS-09, TOP-03 at LT…` (no stretch: the master's timing is unchanged), `Parameters…` |
| I2CS-04, I2CS-08 | `I2CS-04, I2CS-08: on the same edge…` |
| I2CS-06 | `I2CS-06: an ADDR write while addressed…` |
| I2CS-09: SDA released by a START or STOP, the address at a START | `I2CS-09: a START clears ADDRESSED and releases SDA…`, `I2CS-09: a STOP clears ADDRESSED and releases SDA…`, `TOP-02: the slave sees SDA as the wired-AND…` (STOP), `I2CS-06: an ADDR write while addressed…` |
| Section 9: the pointer after a byte the master reads (provisional edge) | `Section 9, provisional edge: the pointer of a read advances…`; the label: `I2CS-01 to I2CS-05, I2CS-08, I2CS-09, TOP-03 at LT…`, `Contract 3 cross-rung equivalence…` |
| TOP-02 | `TOP-02: the slave sees SDA as the wired-AND…`, `I2CS-01 to I2CS-05, I2CS-08, I2CS-09, TOP-03 at LT…` (pull-ups) |
| I2CS-07 | `I2CS-07: a START or STOP before all 8 bits…`, `I2CS-01, I2CS-02, I2CS-05, I2CS-07, TOP-03: an addressed write…` |
| The master's drive (I2CM-07) | `I2CM-07: the master's drive, quarter by quarter…`, `I2CM-07, I2CS-09 at LT: at PRESC 0, 1, 2 and 5…`, `I2CM-07, TOP-03 at LT: with PRESC = 1…`, `LT: a command on another clock…` |
| Section 3, MAP-03, MAP-06 | `Section 3, MAP-03, MAP-06: RO bits ignore writes…` |
| RST-01, RST-02 | `RST-01, RST-02: reset ends a transaction…`, `RST-01: a reset of several cycles…`, `RST-01 at LT: after a power-on reset of 1 or of 4 cycles…`, `RST-01 at LT: a reset of the whole chip at any point…`, `RST-01: when only the master is reset…`, `RST-01, TOP-03 at LT: a wrong answer for a sample…` |
| K2 | `K2: accesses before the first reset edge…` |
| Closed form (contract 3), the answer | `Contract 3: advance_idle(n) equals n steps…`, `predict: …` |
| LT bound 2 | `RST-01, TOP-02 at LT: a reset known when a READ starts…`, `RST-01 at LT: a reset published after a READ started…`, `RST-01, I2CS-01 at LT: a reset before the master samples the ACK…`, `predict, RST-01, RST-03…`, `tests/ip/common/answer_check_test.cpp` |
| LT bound 3 | `LT-I2C-SLAVE-LATE-LOAD: a READ that starts before…`, `… at the platform's final settle…`, `… ahead of simulated time…`, `… is not declared for a WRITE…` |
| Parameters (C5) | `Parameters: an unsupported value of each slave parameter…` |

## Open items

The point awaits clarification of the named requirement.

1. **The pointer after a byte the master reads (section 9, I2CS-09).** The edge on which it advances:
   see Provisional edge. Every report lists `PROVISIONAL-I2C-SLAVE-READ-POINTER` until then.
