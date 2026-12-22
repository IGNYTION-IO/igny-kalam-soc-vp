# KSB address decoder — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2.1 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused).

**Specification IDs covered:** section 3 memory map, MAP-01, MAP-02, MAP-05, MAP-07, KSB-04
(admission of the decoder's own answers), KSB-05 (one select at most).

## Purpose

B10 selects the slave of each load and store from its address. The region is `addr[31:28]`;
inside the peripheral region, the slot is `addr[11:8]` (MAP-01). The decoder forwards the access
to exactly one slave, with the address replaced by the offset inside that slave's window (contract
C1.2), and passes the slave's answer back unchanged (C1.8). An access that selects no slave is
answered by the decoder itself: a load returns 0, a store has no effect (MAP-02). Loads and stores
to the instruction-memory region get the same answer (MAP-07).

| Instance | IP kind | Chip facts it needs (constructor arguments) |
| --- | --- | --- |
| `decoder` | `decoder` | `soc.dmem_bytes`; the occupied peripheral slots |

## Address map

| `addr[31:28]` | `addr[11:8]` | Slave | Offset forwarded | Rule |
| --- | --- | --- | --- | --- |
| `0x0` | — | none: the decoder answers | — | MAP-07 |
| `0x1` | — | DMEM | `addr mod DMEM_BYTES` | MAP-01 |
| `0x2` | an occupied slot | the peripheral at that slot | `addr[7:0]` | MAP-01 |
| `0x2` | a free slot | none: the decoder answers | — | MAP-02 |
| `0x3` to `0xF` | — | none: the decoder answers | — | MAP-02 |

The default chip occupies slots 0 (GPIO), 1 (counters), 2 (SPI master), 3 (SPI slave), 4 (I2C
master), 5 (I2C slave) and 15 (simulation control). Slots 6 to 14 are free. Address bits outside a
window are ignored, so each window aliases: `addr[27:12]` inside the peripheral region, and the
DMEM bits above `DMEM_BYTES` inside its region. The map does not change with the DMEM size (MAP-05).

## Registers

None. The decoder is combinational and holds no state.

## Accesses

| Path | Result |
| --- | --- |
| Load or store to a slave | Forwarded through that slave's socket alone, with the window offset as address. Command, data, length, byte enables, streaming width, extensions and the delay are unchanged. The slave's response, data, typed status and delay come back as the slave left them; the payload's address is restored |
| Load, unmapped | `TLM_OK_RESPONSE`, typed status `ok`. The enabled bytes of the access are 0; a disabled byte keeps the initiator's value (TLM-2.0 generic payload). Counted in `unmapped_reads` |
| Store, unmapped | `TLM_OK_RESPONSE`, typed status `ok`; nothing changes anywhere. Counted in `unmapped_writes` |
| Unmapped access that is misaligned, of length other than 1, 2 or 4, or with an enable outside the access | `TLM_ADDRESS_ERROR_RESPONSE`, typed status `initiator_contract`, code `malformed-access`; nothing transferred |
| Address above `0xFFFF_FFFF` | Not a KSB address. Refused like the line above, and never forwarded: it is not folded into a window |
| Debug read or write to a slave | Forwarded as a load or store is; the slave decides (contract C1.6) |
| Debug read, unmapped | 0 bytes transferred; no fault, no statistic |
| Debug write, unmapped | 0 bytes transferred; `initiator-contract` (`peripheral-debug-write`). There is no backdoor into IMEM through the KSB |

The decoder adds no delay (contract C2): the initiator's clock covers the bus cycle. It offers no
DMI (C1.7).

**Admission.** A routed access is accepted by its slave, which applies K2 like every IP. The
decoder admits only the accesses it answers itself, by the same rule: before the first reset edge,
during reset or `boot_hold`, or a second access in one cycle, it answers `TLM_GENERIC_ERROR_RESPONSE`,
typed status `initiator_contract`, with the K2 code (KSB-04).

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `abstraction` | sim | the view's rung | `ut` on the UT view, `lt` on the LT view | UT, LT | model-only | Selects the timing view; never the chip |
| `trace_tx` | sim | false | true, false | UT, LT | model-only | One trace line per access the decoder answers; never the chip |

The DMEM size and the slot table are not parameters of the instance. They are chip facts the
platform owns and passes to the constructor (C5.1: one name per fact). A DMEM size that is not a
power of two of at least 4 bytes, a slot above 15, or a slot given twice cannot be built and throws
at construction. The platform refuses a size outside MAP-05 before that.

## Variant behaviors

None. An added instance at a free slot is a different chip configuration, not a different
behavior: the decoder selects whatever slots it is given.

## Rungs and deviations

None. Both rungs route identically and give the same unmapped answers.

**LT.** Routing has no time. The decoder's own answers belong to the cycle of their annotated time
and go through K2 admission against the shared control frame.

**UT.** Each access the decoder answers is its own step. Reset and `boot_hold` are platform calls.

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `ksb()` | `tlm_utils::simple_target_socket<…, 32>` | target | From the LSU: `b_transport` and `transport_dbg`; no DMI |
| `dmem()` | `tlm_utils::simple_initiator_socket<…, 32>` | initiator | To DMEM |
| `slot(k)` | `tlm_utils::simple_initiator_socket<…, 32>` | initiator | To the peripheral at slot `k`; exists only for an occupied slot, and asking for another throws `std::out_of_range` |
| control frame (LT) | `control_frame&`, constructor argument | in | Synchronised `rst_n` and `boot_hold` per cycle, shared with every observer |

The decoder drives no device-visible output.

## Statistics

As every IP (contract C9): one JSON object per instance at the end of the run, carrying the chip
configuration identity. Routed accesses are the slave's to count; the decoder counts only those it
answers.

| Name | Counts |
| --- | --- |
| `reads`, `unmapped_reads` | Unmapped loads answered (the same number: the decoder answers no other load) |
| `writes`, `unmapped_writes` | Unmapped stores answered |
| `register_reads`, `register_writes` | Always empty: the decoder has no registers |
| `holes`, `undefined_accesses`, `blocked_accesses` | Always 0 |
| `contract_errors` | Accesses the decoder answered that broke the bus contract or K2, and refused debug writes |
| `model_faults` | Internal consistency failures |
| `cancelled_by_reset` | Always 0: an unmapped store changes nothing |
| `lt_input_skew`, `output_records` | Always 0: no device port |
| `reset_edges` | Clock edges with reset applied |

## Requirements → tests

| Requirement | Tests (`tests/ip/ksb_decoder`) |
| --- | --- |
| MAP-01, KSB-05 selection | `MAP-01, KSB-05: region addr[31:28]…`, `MAP-01, KSB-05, C1.8: one slave per access…` (LT, UT) |
| MAP-01, MAP-05 aliasing | `MAP-01, MAP-05: each region aliases…` |
| MAP-02, MAP-07 unmapped and IMEM region | `MAP-02, MAP-07: free slots…`, `MAP-02: an unmapped load returns 0…`, `MAP-02, MAP-07, C9…` |
| C1.2 window offset, C1.8 answer unchanged, C2 no delay | `MAP-01, KSB-05, C1.8: one slave per access…` (LT, UT) |
| C1.5′ malformed and wide addresses | `C1.5': a misaligned…`, `MAP-01, KSB-05, C1.8: one slave per access…` |
| KSB-04 admission (K2) | `KSB-04, K2: unmapped accesses obey admission…`, `KSB-04, K2: the decoder's own answers…` (LT, UT) |
| C1.6 debug transport | `C1.6: an unmapped debug read…`, `MAP-01, KSB-05, C1.8: one slave per access…` |
| Construction | `Construction refuses…` |
| Statistics and configuration identity | `MAP-02, MAP-07, C9…`, `Configuration: the decoder has the common parameters…` |

## Open items

None in the decoder.
