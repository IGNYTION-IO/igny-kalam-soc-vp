# GPIO — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2.1 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused).

**Specification IDs covered:** section 7 GPIO register table, GPIO-01, GPIO-02, TOP-03 (input
synchroniser), RST-01, RST-03, section 3 register access rules, MAP-03, MAP-06, KSB-04 (bus access
admission).

## Purpose

Eight general-purpose pins: `OUT` drives `gpio_o`, `OE` drives `gpio_oe`, and `IN` reads `gpio_i`
through a two-flop synchroniser. `OUT_SET`, `OUT_CLR` and `OUT_TGL` change `OUT` bits atomically.

## Registers

<!-- registers:begin -->
Instance `soc.gpio0`, base 0x20000000, window 256 bytes. Generated from the register bank; do not edit by hand.

| Offset | Register | Access | Reset | Fields | References |
| --- | --- | --- | --- | --- | --- |
| 0x00 | OUT | RW | 0x00000000 | DATA[7:0] RW | SPEC:7:p9,GPIO-01,TOP-03,SPEC:3:p3 |
| 0x04 | OE | RW | 0x00000000 | DATA[7:0] RW | SPEC:7:p9,GPIO-01,TOP-03,SPEC:3:p3 |
| 0x08 | IN | RO | 0x00000000 | DATA[7:0] RO | SPEC:7:p9,GPIO-01,TOP-03,SPEC:3:p3,GPIO-02,RST-01 |
| 0x0C | OUT_SET | WO | none (no storage) | DATA[7:0] WO | SPEC:7:p9,GPIO-01,TOP-03,SPEC:3:p3 |
| 0x10 | OUT_CLR | WO | none (no storage) | DATA[7:0] WO | SPEC:7:p9,GPIO-01,TOP-03,SPEC:3:p3 |
| 0x14 | OUT_TGL | WO | none (no storage) | DATA[7:0] WO | SPEC:7:p9,GPIO-01,TOP-03,SPEC:3:p3 |
<!-- registers:end -->

Access rules (section 3): a write to `IN` is ignored with no side effect; a read of a WO register
returns 0; a word access to a register-less offset in the window reads 0 and ignores a write
(MAP-06); a byte, halfword or partial-enable access is undefined (MAP-03) and answers with an error.
`OUT_SET`, `OUT_CLR` and `OUT_TGL` act on the `OUT` bits whose write-data bit is 1; data bits above
the pin width have no effect.

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `gpio_width` | structural | 8 | the width the register bank was generated for | UT, LT | mirrored | Number of pins; changes the register map and `kalam.h` |
| `input_sync_stages` | behavioral | 2 | 2 | UT, LT | mirrored | When `IN` follows `gpio_i` (TOP-03, GPIO-01) |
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
| `UT-INPUT-LATENCY` | UT | The two-cycle input latency is not observable: `IN` follows `gpio_i` at the next access | GPIO-01 | First `gpio_i` change at UT |
| `LT-INPUT-SKEW` | LT | An input that arrives after its sampling edge was applied takes effect at the next edge | TOP-03, GPIO-01 | First late input at LT |

UT has no clock: each bus access is one cycle, and its write takes effect before the next access.
Reset and `boot_hold` are platform calls at UT. At LT, every access belongs to the cycle of its
annotated time, and pin changes reach devices as records stamped with their clock edge.

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` | `tlm_utils::simple_target_socket<…, 32>` | target | `b_transport` and `transport_dbg`; no DMI; offsets 0–0xFF |
| `pins_out` | `sc_port<pins_out_if>` (zero or more devices) | out | `gpio_o(value, delay)`, `gpio_oe(value, delay)`; the value takes effect at now + delay |
| `pins_in` | `sc_export<pins_in_if>` | in | `gpio_i(value, delay)`; raw, unsynchronised input |

Before the first reset edge the outputs carry the values the reset state implies (0, 0). A
`gpio_i` pin that no device has driven samples as 0: an unconnected pad has no specified value, so
this is a platform choice, not chip behavior. A peripheral
debug write is refused (0 bytes); a debug read has no side effect and transfers 0 bytes for a hole,
a WO register or before reset.

## Statistics

All counts are events, written as one JSON object per instance at the end of the run. Each record
also carries the chip configuration the platform supplied: `config` (`spec-default`, or
`variant <first 8 hex digits>`), the generated `label`, and the full `config_sha256`. A view
given no well-formed identity refuses it at end of elaboration and reports `config` as
`unidentified`, never as `spec-default`. Debug reads change no statistic.

| Name | Counts |
| --- | --- |
| `reads`, `writes` | Accepted register reads and writes |
| `register_reads`, `register_writes` | The same, per register |
| `holes` | Register-less offsets accessed (MAP-06) |
| `undefined_accesses` | Byte, halfword or partial-enable accesses (MAP-03) |
| `blocked_accesses` | Accesses whose result depends on a point that awaits clarification (none for GPIO) |
| `contract_errors` | Accesses that broke the bus contract |
| `model_faults` | Internal consistency failures (a VP bug) |
| `cancelled_by_reset` | Accesses accepted in the first reset cycle and cancelled by the reset edge |
| `lt_input_skew` | Late inputs at LT |
| `output_records` | Pin changes delivered to devices |
| `reset_edges` | Clock edges with reset applied |

## Requirements → tests

| Requirement | Tests (`tests/ip/gpio`) |
| --- | --- |
| Section 7 register table, RST-01, RST-03 | `T1 reset values…`, `T2 RW round trip…`, `Datasheet registers section…` |
| `OUT_SET`, `OUT_CLR`, `OUT_TGL` | `T3 T5 OUT_SET, OUT_CLR, OUT_TGL…` |
| GPIO-01, TOP-03 | `T5 GPIO-01 IN follows gpio_i…`, `T10 Traces A B D E…`, `T10 long idle…` |
| GPIO-02 | `T1 reset values, GPIO-02…`, `T11 R8 e…`, `T6 UT lifecycle…` |
| Section 3 access rules, MAP-06 | `T2 RW round trip…`, `C1.5' responses…` |
| MAP-03 | `T4 subword and partial enables…`, `C1.5' responses…` |
| KSB-04, RST-02 (admission, one access per cycle) | `T4 malformed accesses…`, `T11 R8 a…`, `T11 R8' b…`, `T11 R8' c / Trace G…`, `T11 K2 order…` |
| Parameters checked and locked at end of elaboration | `T8 refusals…`, `T8 C5.5…` |
| Configuration identity in statistics | `C6.5…` and the identity cases (default and generated-variant builds) |
| Reset with no later access, output chronology | `T12 Trace F…`, `T12 drain…`, `T12 OUT = 1, then reset…` |

## Open items

None. No GPIO behavior awaits clarification.
