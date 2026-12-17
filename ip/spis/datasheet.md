# SPI slave — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2.1 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused) · **provisional:** the edge that captures a word
the host reads, which pin wins when two act on one edge, and that only a mailbox word sets
`HOST_WROTE` (see Clock edges).

**Specification IDs covered:** section 6 boot sequence and SPI slave command set, BOOT-01 to
BOOT-05, MEM-02; section 8 SPI slave register table, SPIS-01 to SPIS-07; SPIS-09, with `HOST_WROTE` set by mailbox
words only (provisional, Clock edges); TOP-03 (2-flop input synchronisers); section 3 register access rules and memory map ("word only"), MAP-03, MAP-06;
RST-01 to RST-03.

## Purpose

An SPI slave with two jobs. It serves the boot commands of section 6, through which an external host
loads the program into the instruction memory while `boot_hold` = 1 and reads it back. And it holds
16 mailbox registers shared between the external host and the core. Firmware sees each host write
in `STATUS.HOST_WROTE`, and whether the host is selecting the slave in `STATUS.SELECTED`.

At UT and LT the slave is a device on an SPI host's transaction-level bus (`spi_device_if`, the SPI
master's datasheet, Ports): each chip-select change and each byte is one call, and the byte carries
the host's clock timing. The view turns the call into the host's `spis_sclk`, `spis_mosi` and
`spis_cs_n` drive on the clock, runs the slave on it, and answers the host with what the slave
drives on `spis_miso` when the host samples it. Words the host writes to the instruction memory
leave through the boot port. The pins belong to the CX rung.

## Registers

<!-- registers:begin -->
Instance `soc.spis0`, base 0x20000300, window 256 bytes. Generated from the register bank; do not edit by hand.

| Offset | Register | Access | Reset | Fields | References |
| --- | --- | --- | --- | --- | --- |
| 0x00 | MBOX0 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x04 | MBOX1 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x08 | MBOX2 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x0C | MBOX3 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x10 | MBOX4 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x14 | MBOX5 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x18 | MBOX6 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x1C | MBOX7 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x20 | MBOX8 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x24 | MBOX9 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x28 | MBOX10 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x2C | MBOX11 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x30 | MBOX12 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x34 | MBOX13 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x38 | MBOX14 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x3C | MBOX15 | RW | 0x00000000 | DATA[31:0] RW | SPEC:8:p11-12,SPIS-03,SPEC:3:p3 |
| 0x40 | CFG | RW | 0x00000000 | CPHA[0:0] RW, CPOL[1:1] RW | SPEC:8:p11-12,SPIS-01,SPEC:3:p3,SPIS-05,SPIS-06 |
| 0x44 | STATUS | mixed | 0x00000000 | HOST_WROTE[0:0] W1C, SELECTED[1:1] RO | SPEC:8:p11-12,SPEC:3:p3,SPIS-07 |
<!-- registers:end -->

Access rules (section 3): every register is a word. Bits above each field read 0 and ignore writes,
so a `CFG` store keeps bits [1:0]. In `STATUS`, writing 1 to `HOST_WROTE` clears it and `SELECTED`
is read-only. A word access to a register-less offset in the window reads 0 and ignores a write
(MAP-06). The window is word only: a byte, halfword or partial-enable access is undefined (MAP-03),
answers with an error and stores nothing. No store is refused: `blocked_accesses` stays 0.

## Behavior

A core store in cycle `c` takes effect at edge `c + 1`. The slave sees each SPI pin through a 2-flop
synchroniser (TOP-03), and `spis_sclk` and `spis_cs_n` through a third flop that detects edges, so
a change the host drives in cycle `c` is acted on at edge `c + 3`. On each edge the slave makes that
edge's core store, then acts on at most one SPI event, in the order `spis_cs_n` fall, `spis_cs_n`
rise, `spis_sclk` edge.

| Event | Effect |
| --- | --- |
| `spis_cs_n` falls | A transaction starts. The mode is `CFG` as it is on this edge, a core store on this edge included (SPIS-05); mode 0 while `boot_hold` = 1, `CFG` unchanged (SPIS-06). `spis_miso_oe` rises. The byte being sent is cleared, so MISO is 0 through the command byte (BOOT-05) |
| `spis_cs_n` rises | The transaction ends; `spis_miso_oe` falls. A write word not yet complete is discarded (BOOT-02) |
| A sampling edge (the leading edge in modes 0 and 2, the trailing edge in modes 1 and 3) | The slave shifts in MOSI, most significant bit first. After 8 bits the byte is complete (below) |
| A shifting edge (the other edge) | The slave drives the next bit on MISO from a flop (SPIS-02). The first shifting edge of a byte loads the byte set to send |

`SELECTED` says whether `spis_cs_n` is active (section 8), and nothing on the chip sees that pin except
through its 2-flop synchroniser (TOP-03). So a read sees a change from the second rising edge after
it, as `IN` does for a GPIO pin (GPIO-01). That is one edge before the edge on which the slave acts
(SPIS-09). `spis_miso_oe` is 1 from
the third rising `clk` edge after `spis_cs_n` falls to the third after it rises (SPIS-02).

**Commands** (section 6). Byte 0 of a transaction is the command. 32-bit data words are sent
least-significant byte first. When a byte completes, the slave also sets the byte it sends next:

| Command | Bytes from the host | What the slave does |
| --- | --- | --- |
| `WRITE_IMEM` 0x02 | word index, then 4 bytes per word | On the sample that completes a word: while `boot_hold` = 1, the word goes to the boot port at the index (MEM-02); otherwise it is ignored. The index advances in 8 bits, 255 to 0; the boot port wraps it within the memory (BOOT-03). `HOST_WROTE` stays as it is (provisional, Clock edges). MISO 0 |
| `READ_IMEM` 0x03 | word index, dummy byte, then 4 bytes per word | Before each word's first byte (at the end of the byte before it) the slave reads the whole word from the boot port, and sends it from byte 3. Without `boot_hold` it sends 0 and reads nothing |
| `WRITE_MBOX` 0x10 | register, then 4 bytes per register | On the sample that completes a word: `MBOX[register]` = the word, `HOST_WROTE` sets, the register advances and wraps 15 to 0. A core store to the same register on this edge loses (SPIS-03); a core clear of `HOST_WROTE` on this edge loses (SPIS-07). MISO 0 |
| `READ_MBOX` 0x11 | register, dummy byte, then 4 bytes per register | Before each word's first byte the slave captures `MBOX[register]`, a core store on that edge included, and sends it from byte 3; the register wraps 15 to 0 |
| `READ_ID` 0x9F | dummy byte, then 4 bytes | Sends 0x4B 0x53 0x4F 0x43 ("KSOC") in bytes 2 to 5, then 0 |
| Any other | | Ignored until `spis_cs_n` rises; MISO 0 (BOOT-01) |

MISO is 0 through the command, index and dummy bytes (BOOT-05).

**What the Spec does not define is refused.** Two host mistakes have no defined result in Spec v1.2.1
(Open items). At both rungs each is an `initiator-contract` fault, raised once on the edge that
receives the byte that shows it, and the slave ignores the rest of the transaction: it writes
nothing and sends 0 until `spis_cs_n` rises. The next transaction starts clean.

| Host mistake | Fault | Details |
| --- | --- | --- |
| `WRITE_MBOX` or `READ_MBOX` names a register above 15 | `mailbox-index-undefined`, on the register byte's last sample | No mailbox register and no `HOST_WROTE` changes. `READ_MBOX` sends 0 for every data byte; that 0 is no register's value. The advance from register 15 to 0 inside a transaction is defined, and no fault |
| A transaction longer than 65 535 bytes, whatever its command | `spi-transaction-overlong`, on the last sample of byte 65 536 | Words completed before stay written: each was written on its own edge, when the transaction was still inside the limit. The word under way is dropped. MISO is 0 from byte 65 536 on |

**At the SoC's speeds** (SPIS-01, BOOT-05). With the host's `spis_sclk` at `clk` / 8, a half period
of 4 clocks, the slave acts on each edge 3 clocks after the host makes it, so the bit it shifts out
is on MISO in the cycle before the host's next sample, in every mode. A faster `spis_sclk` is
outside SPIS-01: the views refuse it (Ports).

**Reset and `boot_hold`.** A reset edge returns every register to its reset value and every flop,
synchronisers included, to its idle value (RST-01, RST-03): nothing selected, MISO 0. `boot_hold`
resets nothing here (RST-02): it forces mode 0 at the next select (SPIS-06) and lets `WRITE_IMEM`
and `READ_IMEM` reach the instruction memory (MEM-02).

## Clock edges (SPIS-09)

The slave acts on the third rising `clk` edge after the host changes a pin: a 2-flop synchroniser,
then the edge that acts. Both rungs follow SPIS-09, with `HOST_WROTE` set by mailbox words only:

| SPIS-09 | The slave |
| --- | --- |
| A mailbox or instruction memory word is written, and `HOST_WROTE` set, on the edge that acts on the word's last sampling `spis_sclk` edge | The word: so, a mailbox word in every mode, an instruction memory word in mode 0, the only mode under `boot_hold` (SPIS-06). `HOST_WROTE`: set on that edge for a mailbox word only, as the section 8 register table says ("set when the host writes any mailbox register"). An instruction memory word leaves it as it is (provisional, below) |
| `spis_miso` changes on the edge that acts on a shift edge | So, in every mode |
| `spis_miso` is set to 0 on the edges that act on `spis_cs_n` falling and rising | So; it stays 0 while deselected and through the command byte (BOOT-05) |
| `CFG` is taken on the edge that acts on `spis_cs_n` falling, a core store on that edge included; mode 0 while `boot_hold` = 1 | So (SPIS-05, SPIS-06) |

`spis_miso_oe` changes on the same edges as the select and the deselect act (SPIS-02).

**Provisional: three points.** SPIS-09 does not name the first two, and the third is how the model
reads it. Until they are clarified, the model follows the reference RTL (kit v1.3.0,
`rtl_ref/p2_spis/spis.sv`) in all three:

| Point | What the model does |
| --- | --- |
| The edge that captures a word for `READ_MBOX` or `READ_IMEM` | The edge that receives the byte before the word's first byte, a core store on that edge included |
| Changes of `spis_cs_n` and `spis_sclk` acted on at one edge | The `spis_cs_n` change is taken; the `spis_sclk` change has no effect |
| Whether an instruction memory word sets `HOST_WROTE` | It does not. SPIS-09 names one edge for "a mailbox or IMEM word is written, and `HOST_WROTE` set", which can be read to include it. The section 8 register table names mailbox registers only, and so does SPIS-07. The model takes SPIS-09 as giving the edge, and the table as giving what sets the bit |

Both rungs declare them from construction: the first two with the label
`PROVISIONAL-SPI-SLAVE-CAPTURE-AND-PIN-ORDER`, the third with
`PROVISIONAL-SPI-SLAVE-HOST-WROTE-MAILBOX-ONLY`. Every run carries both labels, whether or not it
meets one of the points, so no run can leave them out. Each goes when its points are clarified.

**Where the model differs from the reference RTL.** The reference RTL does not clear its shift
register when `spis_cs_n` falls. In modes 0 and 2, after a transaction of whole bytes, that register
holds the byte the slave had set to send next: after a one-word `READ_MBOX`, the first byte of the
next register's word. The command byte's shifting edges send its lower seven bits on MISO, against
BOOT-05. The model follows BOOT-05 and clears the register at the select (Open items).

The reference RTL also takes a mailbox register byte mod 16, and its byte counter stops at 65 535. The
model refuses both cases (Commands, above).

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `mailbox_words` | structural | 16 | 16 | UT, LT | mirrored | The number of mailbox registers: the register map, the mailbox commands' wrap and `kalam.h` |
| `host_write_wins` | behavioral | true | true | UT, LT | mirrored | Which write a mailbox register keeps when the host and the core write it on the same edge (SPIS-03) |
| `synchronizer_stages` | behavioral | 2 | 2 | UT, LT | mirrored | The flops each SPI pin passes before the slave uses it, so the edge it acts on (TOP-03) |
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
| LT | Each byte's pin changes land on the clock edges the host's frame names (the SPI master's datasheet, Ports), from the edge the byte starts on, and the slave acts on them as Behavior says. The answer is what the slave drives at each of the host's samples, given when the byte starts. A `WRITE_IMEM` word reaches the boot port stamped with the edge it completes on: the view wakes on that edge. Exact to the clock, with the bound below | `LT-SPI-SLAVE-ANSWER-AT-START`, `LT-SPI-SLAVE-LATE-SNAP` (below) |
| UT | No time passes. Each byte runs within the host's call, over the host's clocks as steps of this view, so the registers, `STATUS` and the instruction memory hold its result when the call returns | `UT-SPI-SLAVE-IN-CALL`: `SELECTED` and the mailbox are observed only between bytes. `UT-SPI-SLAVE-SELECT-AT-FIRST-BYTE`: a select takes effect at the host's first byte or its deselect, since the host's `spis_sclk` idle level arrives with its first byte, so `SELECTED` reads 0 until then (SPIS-02) |
| Both | | `PROVISIONAL-SPI-SLAVE-CAPTURE-AND-PIN-ORDER` and `PROVISIONAL-SPI-SLAVE-HOST-WROTE-MAILBOX-ONLY` (Clock edges); `SPI-SLAVE-CLOCK-LEVEL-LATE` (below) |

Both rungs run the same core, so for the same calls and core accesses they give the same registers,
`STATUS`, instruction memory and answers to the host. The cross-rung tests check this. A view lists
a deviation from the first call that shows it; the provisional labels from construction.

**The host's drive before its first call.** The view takes the host as deselected, with `spis_sclk`
and `spis_mosi` low, until the host's first call. A board that leaves the pins floating is outside
the model.

**`SPI-SLAVE-CLOCK-LEVEL-LATE`.** The host's `spis_sclk` idle level (its CPOL) reaches the slave
only with the host's first byte. The view places it at the select when the slave has not yet run
past the select (at UT, always: the select waits for that byte), and then nothing changes.
Otherwise (at LT a core access moved the slave past the select first; at either rung the host
changed CPOL while selected) the slave sees that level change as a `spis_sclk` edge where the host
made it earlier, and the view reports it.

**The LT bound, `LT-SPI-SLAVE-ANSWER-AT-START`.** A byte is one call, so the host has its answer when
the byte starts, before the slave has driven it. The answer follows the reset and `boot_hold` that the
platform has published by then, edge by edge: a reset already published for a cycle inside the byte
gives the host the slave's bits before the reset edge and 0 from it on (RST-01). What happens later
cannot change an answer already given: a reset or `boot_hold` change published after the byte
started, a deselect in the middle of the byte, or a core store to the mailbox register being sent.

The view therefore compares every bit of every answer with what the slave drove in the cycle the
host sampled it. If one differs, the host has a byte the pins did not carry, and the view reports it:
one model fault for the byte, `answer-mismatch`, in the cycle of the first sample that differs, and the
statistic `answer_mismatches`. The report comes with the first access, byte or settle that applies
that cycle, the platform's final settle included. The next byte is answered from the slave's real
state. A run without this fault gave the host no such byte, up to its last settle.

`LT-SPI-SLAVE-LATE-SNAP` marks the one case in which an ordinary host and core can meet the bound: a
byte that starts before the slave has set the mailbox byte it sends. In modes 1 and 3 the last sample
of a byte is its final `spis_sclk` edge, so the slave sets the next byte 3 clocks after the byte
ends; a host that starts the next byte within those 3 clocks meets this. The answer assumes no core
store to that mailbox register before the slave sets the byte.

A call whose time lies before an edge this view has already applied (a slave initiator far ahead
of the host) has its late pin changes applied at the next edge and counted in `lt_input_skew`, as
for every IP. From six bits into a `WRITE_IMEM` word's last byte until the word completes, the view
steps the clock edge by edge, since the next edges may write the word.

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` | `tlm_utils::simple_target_socket<…, 32>` | target | `b_transport` and `transport_dbg`; no DMI; offsets 0–0xFF |
| `spi` | `sc_export<spi_device_if>` | in | Bind to an SPI host's chip-select port, such as an SPI master's `cs0` |
| `boot` | `sc_port<boot_port_if, 1>` (zero or one) | out | The boot port into the instruction memory (MEM-02). The platform binds it |

`spi_device_if` (`kalam/ip/spim/spi_bus.hpp`): every byte carries the host's clock timing. At LT its
`clock` must be this view's period and the byte must start on a clock edge; otherwise the view
reports a model fault (`bus-timing`) and answers 0. A `half` period below 4 clocks (`spis_sclk`
faster than `clk` / 8) is outside SPIS-01: the view reports an initiator-contract fault
(`spi-clock-too-fast`), takes nothing from the byte and answers 0, at both rungs.

A host whose slaves share one MISO line keeps every chip select high for at least 3 clocks between
two slaves (SPIS-08): this one stops driving MISO on the third edge after its select rises. The view
sees one host and one select, so it does not check this.

`boot_port_if` (`kalam/ip/spis/spis_views.hpp`): `write_word(index, word, delay)` writes one whole
word at now + `delay`; `read_word(index, word)` reads one as the memory holds it now. Either returns
false when the memory refuses. The platform binds the port to the instruction memory's boot
backdoor, which accepts a write only while `boot_hold` is applied, and wraps an index beyond the
memory within it (BOOT-03). A `WRITE_IMEM` word or `READ_IMEM` read under `boot_hold` with the port
unbound or refused is a model fault (`boot-port-unbound`, `boot-port-refused`) on the slave's edge:
the word is lost, or sent as 0.

A peripheral debug write is refused (0 bytes, `initiator-contract`); a debug read returns the
register value with no side effect.

## Statistics

As every IP (contract C9): one JSON object per instance at the end of the run, carrying the chip
configuration identity. Debug reads change no statistic.

| Name | Counts |
| --- | --- |
| `reads`, `writes`, `register_reads`, `register_writes` | Accepted accesses, in total and per register |
| `holes`, `undefined_accesses`, `contract_errors`, `model_faults` | As every IP |
| `blocked_accesses` | As every IP; the SPI slave refuses no store, so 0 |
| `cancelled_by_reset`, `lt_input_skew`, `output_records`, `reset_edges` | As every IP; the output records are the boot port's, two per word |
| `bus_transfers`, `refused_transfers` | Bytes from the bus; bytes refused (Ports) |
| `selections`, `deselections` | `spis_cs_n` falls and rises the slave acted on |
| `bytes_received` | Bytes the slave received whole |
| `write_imem`, `read_imem`, `write_mbox`, `read_mbox`, `read_id` | Transactions by command |
| `unknown_commands` | Transactions with any other command byte (BOOT-01) |
| `undefined_indexes` | Mailbox commands that named a register above 15 (Commands) |
| `overlong_transactions` | Transactions longer than 65 535 bytes (Commands) |
| `imem_words_written`, `imem_words_ignored` | `WRITE_IMEM` words with `boot_hold` = 1 (sent to the boot port) and with `boot_hold` = 0 |
| `imem_words_read`, `mbox_words_read` | Words captured to send; a read ends having captured the word after its last |
| `mbox_words_written` | `WRITE_MBOX` words |
| `discarded_words` | Write words cut short by `spis_cs_n` rising (BOOT-02) |
| `mode_forced` | Selects under `boot_hold` with `CFG` not mode 0 (SPIS-06) |
| `host_write_wins` | Core stores lost to the host's mailbox write on the same edge (SPIS-03) |
| `host_wrote_set_wins` | Core clears of `HOST_WROTE` lost to a set on the same edge (SPIS-07) |
| `boot_port_writes`, `boot_port_refusals` | Words the boot port accepted; boot port reads and writes refused or unbound |
| `answer_mismatches` | LT only: bytes answered with a level the slave did not drive (`LT-SPI-SLAVE-ANSWER-AT-START`) |

## Requirements → tests

| Requirement | Tests (`tests/ip/spis`) |
| --- | --- |
| Section 8 register table | `Construction…`, `Datasheet registers section…` |
| RST-03 | `RST-03, section 3: reset values…` |
| SPIS-01, SPIS-04 | `SPIS-01, SPIS-04: a mailbox word written and read back in each of the four modes`, `SPIS-01, SPIS-02, SPIS-04, SPIS-05, SPIS-07, section 6 READ_ID at LT…`, `Contract 3 cross-rung equivalence: the same SPI-to-SPI script…`, `SPIS-01, BOOT-05 at LT: a clock faster than clk / 8…`, `UT: a select takes effect…` |
| SPIS-02, SPIS-09, TOP-03 | `SPIS-09: spis_miso changes on the edge…`, `SPIS-09: spis_miso is set to 0…`, `SPIS-09: a mailbox word is written and HOST_WROTE set…`, `SPIS-09, SPIS-06: the mode taken at a select…`, `SPIS-02, TOP-03: spis_miso_oe is 1 from the third rising edge…`, `TOP-03: MOSI passes the same synchroniser as SCLK…`, `Section 6, SPIS-07: WRITE_MBOX writes each word…`, `Section 6, MEM-02, BOOT-03: WRITE_IMEM under boot_hold…` |
| The three provisional points | `Provisional, not named by SPIS-09: READ_MBOX captures a word…`, `Provisional, not named by SPIS-09: when spis_cs_n and spis_sclk changes…`, `Section 8 HOST_WROTE, MEM-02, SPIS-09: a WRITE_IMEM word leaves HOST_WROTE as it is…`, and the same at LT and at UT |
| SPIS-03, SPIS-07 | `SPIS-03, SPIS-07: on the same edge…`, `Section 6, SPIS-07: WRITE_MBOX writes each word…` |
| SPIS-05 | `SPIS-05: a CFG write while selected…` |
| SPIS-06, RST-02 | `SPIS-06, RST-02: while boot_hold = 1…` |
| Section 6 commands, MEM-02 | `Section 6, BOOT-05: READ_ID…`, `Section 6, SPIS-07: WRITE_MBOX…`, `Section 6, MEM-02, BOOT-03: WRITE_IMEM under boot_hold…`, `Section 6, MEM-02: WRITE_IMEM is ignored…`, `Section 6: READ_IMEM under boot_hold…`, `Section 6, MEM-02, BOOT-01 to BOOT-05 at LT…`, `Contract 3 cross-rung equivalence: the same boot script…` |
| BOOT-01 | `BOOT-01: an unknown command…`, `Section 6, MEM-02, BOOT-01 to BOOT-05 at LT…` |
| BOOT-02 | `BOOT-02: spis_cs_n rising mid-word…`, `Section 6, MEM-02, BOOT-01 to BOOT-05 at LT…` |
| BOOT-03 | `Section 6, MEM-02, BOOT-03: WRITE_IMEM under boot_hold…` (the 8-bit index; the wrap within the memory is the platform's) |
| BOOT-04 | `Section 6, MEM-02, BOOT-01 to BOOT-05 at LT…`, `Contract 3 cross-rung equivalence: the same boot script…` |
| BOOT-05 | `Section 6, BOOT-05: READ_ID…`, `BOOT-05: MISO is 0 through a command byte…`, `Section 6, MEM-02, BOOT-01 to BOOT-05 at LT…` |
| The host's drive (SPIM-01, SPIM-06) | `SPIM-01, SPIM-06: the host's drive for a byte in each mode…` |
| Section 3, MAP-03, MAP-06 | `Section 3, MAP-03, MAP-06: RO bits ignore writes…` |
| RST-01 | `RST-01: reset ends a transaction…`, `RST-01 at LT: a reset known when a byte starts…`, `RST-01 at LT: a reset published after a byte started…`, `predict: follows the published controls…` |
| A mailbox register above 15 | `Section 6: WRITE_MBOX naming a register above 15…`, `Section 6: READ_MBOX naming a register above 15…`, `Section 6: a word index above 15 is valid…`, `Section 6 at LT: WRITE_MBOX and READ_MBOX of a register above 15…`, `Contract 3 cross-rung equivalence: the same undefined commands…` |
| A transaction longer than 65 535 bytes | `A transaction longer than 65,535 bytes is reported once…`, `A transaction longer than 65,535 bytes is a fault…` |
| K2 | `K2: accesses before the first reset edge…` |
| Closed form (contract 3), the answer | `Contract 3: next_output_edge…`, `Contract 3: advance_idle(n) equals n steps…`, `Contract 3: advance_idle(n) leaves every flop…`, `Contract 3: a reset of several cycles…`, `The MISO record: …`, `predict: …` |
| The LT bound, the clock level | `RST-01 at LT: …`, `SPIS-02 at LT: a deselect in the middle of a byte…`, `LT-SPI-SLAVE-LATE-SNAP: a byte that starts before…`, `SPI-SLAVE-CLOCK-LEVEL-LATE at LT…`, `SPIS-01, SPIS-02, SPIS-04, SPIS-05, SPIS-07, section 6 READ_ID at LT…` (each CPOL change at a select) |
| The boot port (MEM-02) | `MEM-02 at LT: a WRITE_IMEM word or READ_IMEM capture under boot_hold with the boot port unbound…`, `MEM-02 at LT: a host ahead of simulated time…`, `Section 6, MEM-02, BOOT-01 to BOOT-05 at LT…` |
| Parameters (C5) | `C5: an unsupported value of each slave parameter…` |

## Open items

Each point awaits clarification of the named requirement.

1. **Two points SPIS-09 does not name:** the edge that captures a word the host reads, and which
   change is taken when `spis_cs_n` and `spis_sclk` are acted on at one edge. The model follows the
   reference RTL (Clock edges).
2. **`HOST_WROTE` and an instruction memory word** (SPIS-09 against the section 8 register table). The
   model sets the bit for mailbox words only (Clock edges).
3. **A mailbox register byte above 15** (section 6). Spec v1.2.1 names registers 0 to 15 and does not
   say what a larger one does. The model refuses it with a fault (Commands). The reference RTL takes
   it mod 16, which would overwrite or show a register the host did not name.
4. **MISO through the command byte.** In modes 0 and 2 the reference RTL can send bits of the byte it
   had set to send next when the last transaction ended, against BOOT-05 (Clock edges). The model
   follows BOOT-05 and sends 0.
5. **A transaction longer than 65 535 bytes** (section 6). Spec v1.2.1 sets no limit and the reference
   RTL's byte counter stops there, after which the place of a byte in its word is lost. The model
   refuses it with a fault (Commands).
