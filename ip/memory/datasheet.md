# Memories (IMEM, DMEM) — datasheet

**Kalam IP contract 3** · source: Kalam-SoC Specification, Spec v1.2.1 · rungs implemented: UT, LT
(CX: not implemented; `abstraction = cx` is refused).

**Specification IDs covered:** section 3 memory map, MAP-01, MAP-05, MAP-07, MEM-01 to MEM-04,
KSB-01 (store at the closing edge, enabled bytes only), KSB-02 (combinational read), KSB-04 (bus
access admission), RST-02, D1.

## Purpose

Two word arrays of flip-flops. **IMEM** (B2) holds the program: `IMEM_BYTES / 4` words, read by
the fetch port at `pc[IMEM_AW+1:2]` and written only by the SPI boot port while `boot_hold = 1`.
**DMEM** (B9) holds data: `DMEM_BYTES / 4` words with four byte enables, a KSB target read
combinationally and written at the edge that closes the store. Every word of both is 0 after a
reset edge; `boot_hold` clears nothing.

| Instance | IP kind | Size (chip parameter, MAP-05) | Allowed | Default |
| --- | --- | --- | --- | --- |
| `imem` | `imem` | `soc.imem_bytes` | 256, 512, 1024 | 1024 (D1) |
| `dmem` | `dmem` | `soc.dmem_bytes` | 256, 512, 1024, 2048, 4096 | 256 (D1) |

## Registers

None. A memory is a word array, not a register bank.

## Accesses

| Path | Memory | Width | Alignment | Offset | Result |
| --- | --- | --- | --- | --- | --- |
| KSB load or store | DMEM | 1, 2 or 4 bytes; any byte enables inside the access | natural | below `DMEM_BYTES` | Read: the addressed bytes, from bit 0, into the enabled payload bytes only. Store: the enabled bytes, at the closing edge |
| Fetch port read | IMEM | 4 bytes, all enabled (no enable array, or all four enabled) | `pc[1:0] = 0` | any: bits above `IMEM_BYTES` are ignored (MEM-01) | The word at `pc[IMEM_AW+1:2]`. Any other width or enable pattern is `malformed-access` and leaves the payload untouched |
| Fetch port write | IMEM | — | — | — | `initiator-contract` (`fetch-port-write`); nothing changes |
| Debug read | both | 1, 2 or 4 bytes | natural | below the size | The addressed bytes, into the enabled payload bytes only; no side effect, no statistic |
| Debug write (boot backdoor) | DMEM | 1, 2 or 4 bytes | natural | below the size | Written at once, inside the backdoor window only |
| Debug write (boot backdoor) | IMEM | 4 bytes, all enabled (MEM-02) | word | below the size | Written at once, inside the backdoor window only |

The address decoder removes the region bits (MAP-01, contract C1.2), so a memory sees the offset
inside its window. A DMEM offset at or above `DMEM_BYTES` therefore means the decoder forwarded an
address it should have aliased: it is an initiator-contract error, never a silent alias. The
decoder never forwards a load or store to IMEM (MAP-07); an attempt is an initiator-contract error.

**Byte enables on reads.** `ksb_be` qualifies stores only (KSB-01); a load in hardware reads the
whole word and the core picks its bytes. The VP's CPU therefore enables every byte of a load. A
TLM initiator may still send read byte enables. A DMEM read with any pattern inside the access is
accepted and counted, and only its enabled bytes are written into the payload; a disabled byte
keeps the initiator's value (TLM-2.0 generic payload), even when every byte is disabled. The
fetch port accepts only a whole enabled word.

A misaligned, odd-length or out-of-range access transfers nothing and changes nothing. It answers
`TLM_ADDRESS_ERROR_RESPONSE`, typed status `initiator_contract`, code `malformed-access`.

**The boot backdoor (contract R6).** A loader places a program by debug writes, standing in for
the SPI boot port. A debug write is accepted only in a cycle `c` whose control snapshots `ctrl(c−1)`
and `ctrl(c)` both have `rst_n = 1` and `boot_hold = 1`, after the first reset edge. That excludes:

- the first held cycle, where a store accepted in it may still land at its closing edge (K2 b′);
- any cycle next to a reset, whose edge would erase the word (MEM-04).

Any other debug write transfers 0 bytes and raises `initiator-contract`:
`debug-write-outside-boot-hold`, or `malformed-debug-write` for a bad payload. An IMEM debug write
is never aliased: the loader addresses the memory by its own size.

At UT, call `reset()` and then `set_boot_hold(true)` before loading. The other order leaves the
cycle after the reset edge as the current one, and that cycle is not a backdoor cycle.

## Parameters

| Parameter | Class | Default | Allowed | Rungs | RTL | What it changes at SoC level |
| --- | --- | --- | --- | --- | --- | --- |
| `abstraction` | sim | the view's rung | `ut` on the UT view, `lt` on the LT view | UT, LT | model-only | Selects the timing view; never the chip |
| `trace_tx` | sim | false | true, false | UT, LT | model-only | One trace line per bus access; never the chip |

The size is not a parameter of the instance. It is the chip-level `soc.imem_bytes` or
`soc.dmem_bytes`, which the platform owns and passes to the constructor (C5.1: one name per fact).
A size outside MAP-05 is refused at end of elaboration with `kalam/config/refused`, naming the chip
parameter, and the platform stops. A size that is not a positive multiple of 4 cannot be built and
throws at construction.

## Variant behaviors

None. A non-default size is a different specified chip (MAP-05), not a different behavior.

## Rungs and deviations

None. Both rungs give the same contents for the same accesses.

**LT.** Every access belongs to the cycle of its annotated time. A DMEM access goes through K2
admission; a store is staged and takes effect at the edge that closes its cycle. A fetch is a pure
read of the state after edge `c`. It has no admission and no side effect, so it needs the control
frame only through `ctrl(c−1)` and can be made before the core publishes `ctrl(c)`.

**UT.** Each access is its own step, consumed at the next edge before `b_transport` returns, so a
load after a store reads the stored value. Reset and `boot_hold` are platform calls.

## Ports

| Port | Kind | Direction | Notes |
| --- | --- | --- | --- |
| `socket` (DMEM) | `tlm_utils::simple_target_socket<…, 32>` | target | KSB load and store: `b_transport`, and `transport_dbg` for debug and the backdoor; no DMI |
| `socket` (IMEM) | `tlm_utils::simple_target_socket<…, 32>` | target | The fetch port: `b_transport` reads only; `transport_dbg` for debug and the backdoor; no DMI |
| control frame (LT) | `control_frame&`, constructor argument | in | Synchronised `rst_n` and `boot_hold` per cycle, shared with every observer |

The memories drive no device-visible output.

## Statistics

As every IP (contract C9): one JSON object per instance at the end of the run, carrying the chip
configuration identity. Debug reads and backdoor writes change no statistic.

| Name | Counts |
| --- | --- |
| `reads` | Accepted DMEM loads, or IMEM fetches |
| `writes` | Accepted DMEM stores |
| `register_reads`, `register_writes` | Always empty: a memory has no registers |
| `holes`, `undefined_accesses`, `blocked_accesses` | Always 0 |
| `contract_errors` | Accesses that broke the bus or port contract, and refused backdoor writes |
| `model_faults` | Internal consistency failures |
| `cancelled_by_reset` | Stores accepted in the first reset cycle and cancelled by the reset edge |
| `lt_input_skew`, `output_records` | Always 0: no device port |
| `reset_edges` | Clock edges with reset applied |

## Requirements → tests

| Requirement | Tests (`tests/ip/memory`) |
| --- | --- |
| MAP-05 sizes | `MAP-05: the size domains…`, `MAP-05: sizes outside the domain are refused…` |
| MEM-04 reset, `boot_hold` keeps contents | `MEM-04: every word is 0…`, `R6, R8 f, RST-02…`, `MEM-04, R6: IMEM is zeroed…`, `UT: load under hold…` |
| MEM-03, KSB-01, KSB-02 byte lanes | `KSB-01, MEM-03…`, `C1.4, KSB-02…`, `LT KSB-01, MEM-03…` |
| C1.2, C1.4 bus contract | `C1.2, C1.4…`, `C1.4: a misaligned or out-of-window access…` |
| Reset cancels a store in its first cycle (R8 c) | `R8 c, MEM-04…` |
| MEM-01 fetch port, aliasing and purity | `MEM-01: the fetch port reads…`, `MEM-01: a fetch is a pure read…`, `MEM-01: fetch-port contract…`, `LT MEM-01…`, `UT MEM-01…`, `MEM-01: the fetch port refuses any read but a whole enabled word…` |
| Read byte enables (TLM-2.0 generic payload) | `TLM byte enables: a DMEM read leaves disabled caller bytes untouched…` |
| MAP-07, MEM-02: no KSB write reaches IMEM | `MEM-01: fetch-port contract…`, `LT MEM-01…` |
| Boot backdoor window (R6, R8 g) | the four `R8 g` cases, `R6, R8 g: the boot backdoor through debug transport`, `UT: load under hold…` |
| Debug reads have no side effect (C1.6) | `C1.6: debug reads change nothing…` |
| Closed form equals edge-by-edge stepping | `Closed form: idle edges change nothing…` |
| Statistics and configuration identity | `C9: statistics carry the identity…` |

## Open items

None in the memories. The SPI boot port that writes IMEM in hardware (MEM-02, BOOT-01 to BOOT-05)
belongs to the SPI slave and is modelled with it; BOOT-03 makes its word index wrap within the
memory.
