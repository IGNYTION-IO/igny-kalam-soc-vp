# SPI master — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2.1 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused).

**Specification IDs covered:** section 8 SPI master register table, SPIM-01 to SPIM-07, section 2
(`spim_cs_n`, two chip selects), section 3 register access rules and memory map ("word only"),
MAP-03, MAP-06, KSB-03 (RXDATA's read side effect), KSB-04 (bus access admission), RST-01 to
RST-03.

## Purpose

An SPI master that sends and receives one byte per `TXDATA` store, in any of the four SPI modes and
in either bit order. Firmware drives the chip selects itself, so a multi-byte transaction keeps its
device selected (SPIM-04).

At UT and LT the SPI bus is a transaction. A device binds to one chip-select port and sees two
events: its chip select changing, and one call per byte while it is selected. The pins
(`spim_sclk`, `spim_mosi`, `spim_miso`, the idle clock level of SPIM-03) belong to the CX rung.

## Registers

<!-- registers:begin -->
Instance `soc.spim0`, base 0x20000200, window 256 bytes. Generated from the register bank; do not edit by hand.

| Offset | Register | Access | Reset | Fields | References |
| --- | --- | --- | --- | --- | --- |
| 0x00 | CTRL | RW | 0x00000000 | EN[0:0] RW, CPHA[1:1] RW, CPOL[2:2] RW, LSB_FIRST[3:3] RW, CS_ASSERT[4:4] RW, CS_SEL[5:5] RW | SPEC:8:p10-11,SPIM-03,SPIM-04,SPEC:3:p3 |
| 0x04 | CLKDIV | RW | 0x00000003 | DIVISOR[7:0] RW | SPEC:8:p10-11,SPIM-03,SPEC:3:p3 |
| 0x08 | TXDATA | WO | none (no storage) | DATA[7:0] WO | SPEC:8:p10-11,SPIM-02,SPEC:3:p3,SPIM-05,SPIM-06 |
| 0x0C | RXDATA | RO | 0x00000000 | DATA[7:0] RO | SPEC:8:p10-11,KSB-03,SPEC:3:p3,SPIM-06,SPIM-07 |
| 0x10 | STATUS | RO | 0x00000000 | BUSY[0:0] RO, RX_VALID[1:1] RO | SPEC:8:p10-11,SPIM-02,SPEC:3:p3,SPIM-06,SPIM-07 |
<!-- registers:end -->

Access rules (section 3): a `TXDATA` read returns 0. A write to `RXDATA` or `STATUS` is ignored and
has no side effect; in particular it does not clear `RX_VALID`. A word access to a register-less
offset in the window reads 0 and ignores a write (MAP-06). The window is word only: a byte,
halfword or partial-enable access is undefined (MAP-03), answers with an error and starts nothing.
Bits above each field read 0 and ignore writes.

## Behavior

A store in cycle `c` takes effect at edge `c + 1`. "While BUSY = 1" means BUSY as a read in cycle
`c` would return it, so a store whose edge is the completion edge is still ignored.

| Event | Effect |
| --- | --- |
| `TXDATA` store, `EN = 1`, not busy | At edge `s = c + 1`: BUSY rises (reads 1 from the next instruction, SPIM-02), one transfer record goes to the selected device, and the transfer lasts 16 × (`CLKDIV` + 1) clocks (SPIM-06) |
| `TXDATA` store, `EN = 0` | Ignored: no transfer, BUSY stays 0 (SPIM-05) |
| `TXDATA` store while busy | Ignored (section 8 table) |
| `CTRL` or `CLKDIV` store while busy | Ignored (SPIM-03) |
| Completion edge `s + 16 × (CLKDIV + 1)` | BUSY falls, `RXDATA` is loaded with the reply and `RX_VALID` is set, together (SPIM-06). A full `RXDATA` is overwritten; there is no overrun flag (SPIM-07) |
| `RXDATA` read | Returns the stored byte and clears `RX_VALID` at the read's closing edge (KSB-03). If that edge is the completion edge, the read returns the old byte, `RXDATA` then holds the new one and `RX_VALID` ends set (SPIM-07) |
| A transfer starts | `RX_VALID` is not cleared (SPIM-07) |

**Bit order (SPIM-01).** A transfer record carries the byte in wire order, bit 7 being the first bit
on `spim_mosi`. MSB-first sends `TXDATA[7:0]` unchanged; LSB-first sends it reversed. The reply is
in wire order too and is reversed back the same way, so the first bit received lands in bit 7
(MSB-first) or bit 0 (LSB-first).

**Chip selects (SPIM-04).** `spim_cs_n[CS_SEL]` is low while `CS_ASSERT = 1`; otherwise both are
high. Only a `CTRL` store or a reset changes them, and a change reaches the device at the store's
edge. Both are high from power-on, before the first reset edge (contract R2).

**MISO with no device.** A transfer with no select low, or with the selected port unbound, has no
device to drive MISO. The undriven input samples 0, as every undriven input in this VP does, so
`RXDATA` receives 0. It is counted in `undriven_transfers`, and the first one is reported once with
`miso-undriven` at `SC_INFO`. This is a board fact the specification does not define, not chip
behavior.

**Reset.** A reset edge returns every register to its reset value (RST-01, RST-03), ends a transfer
in progress without loading `RXDATA` (`aborted_by_reset`) and raises both chip selects. A `TXDATA`
store accepted in the first reset cycle is cancelled by the reset edge (contract R4) and never
reaches a device. `boot_hold` resets and stops nothing here (RST-02): a transfer started before it
completes during it.

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `chip_selects` | structural | 2 | 2 | UT, LT | mirrored | Number of `spim_cs_n` lines; changes `CTRL.CS_SEL` and `kalam.h` |
| `clkdiv_reset` | behavioral | 3 (the generated reset value) | 3 | UT, LT | mirrored | `CLKDIV` after reset, so the SPI clock firmware gets before it writes `CLKDIV` (clk / 8) |
| `abstraction` | sim | the view's rung | `ut` on the UT view, `lt` on the LT view | UT, LT | model-only | Selects the timing view; never the chip |
| `trace_tx` | sim | false | true, false | UT, LT | model-only | One trace line per bus access; never the chip |

Another chip-select count or another `CLKDIV` reset value would need a reviewed variant contract
(`regmap.yaml`: `requires_separate_reviewed_variant_contract`), so both are refused for now. The
instance count and slot are composition facts the platform owns.

Every value is checked once, at end of elaboration, whether it came from a preset, the constructor
or a write during elaboration. A refused value is reported with `kalam/config/refused`, and the
platform stops. Every parameter is then locked.

## Variant behaviors

None: no parameter changes behavior yet. Every `CLKDIV` value is legal, including 0. A divider below
3 runs `spim_sclk` faster than clk / 8, beyond what the Kalam-SoC SPI slave is specified for
(SPIS-01); that is the slave's limit, not the master's.

## Rungs and deviations

| Rung | Timing | Deviation |
| --- | --- | --- |
| LT | BUSY lasts 16 × (`CLKDIV` + 1) clocks of the configured period from the edge after the store. Records reach the device stamped with their edge, through the view's wake-up, `settle` or a later access | `LT-SPI-BYTE-REPLY`: the selected device answers the whole byte when the transfer starts. MISO is not sampled bit by bit on `spim_sclk` edges, so a device whose MISO bit depends on MOSI bits of the same byte is not modelled |
| UT | No time passes. A transfer completes within its `TXDATA` store's `b_transport` | `UT-TRANSFER-INSTANT`: BUSY is never observed, and `RXDATA` holds the reply at the next access (SPIM-02, SPIM-06; ADR ladder "BUSY is never observed") |

Both rungs run the same core, so for the same stores and replies they give the same `RXDATA`,
`STATUS` and device frames. The cross-rung test checks this in every mode and bit order.

**LT and a decoupled initiator.** An initiator ahead of kernel time may reach the completion edge in
one access. The device is called for the start edge first, with a `delay` naming that edge, and its
reply is recorded at that time; the completion edge then samples it. No reply arrives late
(`lt_input_skew` stays 0).

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` | `tlm_utils::simple_target_socket<…, 32>` | target | `b_transport` and `transport_dbg`; no DMI; offsets 0–0xFF |
| `cs0`, `cs1` | `sc_port<spi_device_if, 1>` (zero or one each) | out | The device on `spim_cs_n[0]` and `spim_cs_n[1]`. One device per select, since two would both drive MISO. Unbound means nothing is wired there |

`spi_device_if` (`kalam/ip/spim/spi_bus.hpp`):
- `chip_select(selected, delay)`: the device's select changed at now + delay.
- `transfer(frame, delay)`: one byte starting at now + delay. `frame` holds `mosi` (wire order),
  `cpol`, `cpha`, `duration` (16 × (`CLKDIV` + 1) clocks at LT, zero at UT), `clock` (the clock
  period at LT, zero at UT) and `half` (`CLKDIV` + 1, the clocks per `spim_sclk` half period, at
  both rungs). From these a device that works on the clock, such as the SPI slave, places each
  `spim_sclk` and `spim_mosi` change on its edge; the header (`spi_bus.hpp`) gives the toggle and
  data edges of each mode. It returns the byte the device drives on MISO, in wire order.

A device is called only while its select is low. A peripheral debug write is refused (0 bytes,
`initiator-contract`); a debug read returns the register value with no side effect, so it does not
clear `RX_VALID`.

## Statistics

As every IP (contract C9): one JSON object per instance at the end of the run, carrying the chip
configuration identity. Debug reads change no statistic.

| Name | Counts |
| --- | --- |
| `reads`, `writes`, `register_reads`, `register_writes` | Accepted accesses, in total and per register |
| `holes`, `undefined_accesses`, `blocked_accesses`, `contract_errors`, `model_faults` | As every IP; `blocked_accesses` is always 0, since no SPI master behavior awaits clarification |
| `cancelled_by_reset` | Stores accepted in the first reset cycle and cancelled by the reset edge |
| `lt_input_skew` | Replies recorded after their sampling edge; 0 by construction |
| `output_records`, `reset_edges` | As every IP |
| `transfers` | Transfers started |
| `completed` | Transfers that loaded `RXDATA` |
| `busy_cycles` | LT: clocks applied with a transfer in progress (16 × (`CLKDIV` + 1) per completed transfer). UT has no clock, so it prints `"n/a (UT)"`, before and after any transfer |
| `tx_ignored_disabled` | `TXDATA` stores ignored because `EN = 0` (SPIM-05) |
| `tx_ignored_busy` | `TXDATA` stores ignored while busy |
| `config_ignored_busy` | `CTRL` or `CLKDIV` stores ignored while busy (SPIM-03) |
| `aborted_by_reset` | Transfers ended by a reset edge |
| `undriven_transfers` | Transfers with no device to drive MISO |

## Requirements → tests

| Requirement | Tests (`tests/ip/spim`, `tests/devices/spi_loopback`) |
| --- | --- |
| Section 8 register table | `Construction…`, `Datasheet registers section…` |
| RST-03, R2 | `RST-03, R2, section 3: reset values…` |
| SPIM-01 | `SPIM-01: modes and bit order…`, `Contract 3 cross-rung equivalence…`, `SPIM-01, SPIM-05, UT-TRANSFER-INSTANT…`, loopback `SPIM-01, SPIM-04: the loopback returns every byte…` |
| SPIM-02, SPIM-06 | `SPIM-02, SPIM-06: BUSY from the instruction…`, `SPIM-06: the duration follows CLKDIV…`, `SPIM-02, SPIM-04, SPIM-06, E6, R2…` (LT) |
| SPIM-03 | `SPIM-03, section 8: CTRL, CLKDIV and TXDATA writes while BUSY…` |
| SPIM-04 | `SPIM-04: only CS_ASSERT drives a select low…`, `SPIM-02, SPIM-04, SPIM-06, E6, R2…` (LT) |
| SPIM-05 | `SPIM-05: TXDATA while CTRL.EN = 0…`, `SPIM-01, SPIM-05, UT-TRANSFER-INSTANT…` |
| SPIM-07, KSB-03 | `SPIM-07: RX_VALID survives…`, `SPIM-04, SPIM-07, E6: a decoupled CPU's select…` (LT) |
| Section 3, MAP-03, MAP-06 | `Section 3, MAP-03, MAP-06, KSB-03…` |
| RST-01, RST-02, R4 | `RST-01, RST-02, R4: reset ends a transfer…` |
| K2 | `K2: accesses before the first reset edge…` |
| Closed form (contract 3) | `Contract 3: advance_idle(n) equals n steps…` |
| Parameters (C5) | `C5: unsupported chip_selects and clkdiv_reset are refused…` |

## Open items

None that block. There is no SPI flash device: no source names the part or its command set, so the
flash test device waits for that answer.
