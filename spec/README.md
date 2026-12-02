# Kalam-SoC register contract — Spec v1.2

`regmap.yaml` records the Spec v1.2 defaults: seven MMIO banks, 51 registers,
Harvard memories, address decoding, SPI boot commands and configuration
parameters. `generate.py` emits plain C++ bank descriptors, a firmware header
and SV constants. `include/kalam/regs/bank.hpp` provides the shared storage
and access engine; the IP core supplies computed values and effects.
The default configuration is labelled **Kalam v1.2**. Non-default chip
configurations must be labelled variants by the later generator and runner.

The file uses JSON syntax, a subset of YAML 1.2, so the managed Python's
standard library reads it without another parser. Addresses are decimal
integers; base plus offset gives each canonical register address. The address
decoder also implements the source's aliases, not only canonical addresses.

Spec v1.2 governs behavior. Its v1.2 title and change history identify the version;
the PDF filenames and running headers are unversioned. The archive hash and the hashes of
its three documents (Specification, Software Interface and Programming Guide, Architecture and
Virtual Prototype) pin the source. The software guide gives the Specification precedence; the
architecture document is a cross-check. The documents are not distributed here.

Every register records fields, access, reset evidence, read/write effects and
requirement references. `SPEC:8:p11` means section 8, PDF page 11. All 80
numbered Spec v1.2 requirements appear in `requirements`; MAP-03 remains
explicitly undefined, while the other source requirements are specified.
The VP architecture determines abstraction deviations and checking mechanisms.

No register is classified `needs_clarification`, and none has an
unknown reset or null field width. Seven WO actions are `not_storage`, with a
null reset value; that null means no stored state, rather than an unknown zero.
Unknown-value types remain available for future source gaps and are never
permission to invent a value.

- GPIO IN and both GPIO synchronizer stages reset to zero (GPIO-02).
- The chip reset synchronizer starts at zero. Both boot-hold synchronizer
  stages reset to one under synchronized reset (RST-04); once that reset
  releases, raw boot-hold propagates over two clocks. This is the only new
  hardware requirement in v1.2; the 51 register layouts and resets are unchanged.
- CYCLE, INSTRET and both high-half latches reset to zero; HI before a LO read
  returns zero after `rst_n` reset. HI after a boot-only reload, before a new
  LO snapshot, remains conditional under `Q-CNT05` (open point on CNT-05). `boot_hold` clears/stops both counters. LO returns the
  pre-increment low half and captures the high half of that same snapshot
  at the closing edge (CNT-04..06). Six internal reset states are explicit.
- The chip-wide section 3 legend makes RO writes no-ops without a read side
  effect, WO reads zero, and unused bits read-zero/ignore-write.
- A register-less offset in a selected window returns zero/ignores writes
  without halting (MAP-06). Data accesses to IMEM do the same (MAP-07);
  instruction contents remain reachable only through fetch/SPI boot.
- CLKDIV is 8 bits, PRESC 12 bits and I2C-slave REG0..REG7 8 bits.
  SPI-slave CFG is CPHA at bit 0 and CPOL at bit 1.
- SPI/I2C timing, enable/busy handling, deferred configuration updates and
  same-clock external-event priorities are recorded in `behavior` and the
  affected register effects. These records define required behavior; they
  do not claim that a model implements it.

MAP-01 decodes the top nibble, then peripheral slot bits 11:8; bits 27:12 are
ignored for peripherals. Memory address bits above the configured size alias
within the memory window. The checker reconciles free/unselected slots with
actual bank slots. Unselected regions follow MAP-02. MAP-03 peripheral
byte/halfword access remains undefined and must be reported honestly.

`parameters` distinguishes spec, structural and behavioral controls. MAP-05
allows IMEM sizes 256/512/1024 and DMEM powers of two 256–4096. Both defaults
remain 1024/256. A null `allowed_values` on another modeling knob admits its
default only; other variant behavior requires a reviewed contract. Generation
accepts `soc.imem_bytes`, `soc.dmem_bytes`, `soc.clock_hz` and the complete
`soc.instances` inventory. Other CCI leaf controls await the IP/platform
consumer; unknown names are refused even when their proposed value is zero.
Legal register field values and tested external-protocol rates are separate:
every CLKDIV/PRESC field value is legal, including zero.

This register contract does not cover the reference RTL kit or establish reference
acceptance. No student-port compatibility, ISA acceptance against supplied tests or SV model
view is claimed.

Run from the repository root with the Python interpreter igny provides. The
source check needs the Kalam-SoC specification archive (`Dksf-docs-v1.2.zip`),
which is not part of this repository; nothing else here, including the build and
CTest, needs it:

```sh
python3 -B spec/check_regmap.py
python3 -B spec/check_regmap.py --selftest
python3 -B spec/check_sources.py --archive /path/to/Dksf-docs-v1.2.zip
python3 -B spec/check_resets.py
python3 -B spec/check_resets.py --selftest
```

The structural checker rejects stale baseline labels, malformed fields,
overlapping registers, wrong access rules, changed alias/decode behavior and
invalid memory-size domains. The source checker reads the archive in memory,
checks its complete hash and its three documents. It writes no source extraction
and fails on missing or stale input.

`check_resets.py` uses a separate SPEC-table transcription for 44 explicit
stored-register resets, seven non-storage actions and six internal reset
states, plus RST-04: both chip boot-hold synchronizer stages reset to one
under synchronized `rst_n`. Its mutation checks cover counter/latch/GPIO
synchronizer/divider resets and both boot-hold stages and their reset source. `source_oracle.py` adds an independent transcription of all 51 register
offsets, field widths/positions/access and resets, as well as access effects,
parameter defaults/domains and the clarified behavior records. Its literal
archive/SPEC pins prevent an internally consistent older archive from being
relabeled v1.2. Emitters read only `regmap.yaml` and validated configuration;
the oracle is a guard, never a source of generated values.

## Generate and verify

Run with the Python interpreter igny provides. These commands use only the standard
library; compilation checks need the host C/C++ compiler and Verilator 5.052 from
igny. The source archive is read in place without extraction.

```sh
python3 -B spec/generate.py
python3 -B spec/generate.py --check
python3 -B spec/run_checks.py --archive /path/to/Dksf-docs-v1.2.zip \
  --cxx /usr/bin/g++ --cc /usr/bin/gcc --verilator /path/to/managed/verilator
python3 -B spec/tests/mutations.py --cxx /usr/bin/g++
```

The five default artifacts are `fw/kalam.h`, `rtl/pkg/kalam_regmap_pkg.sv`,
`spec/generated/include/kalam/regs/generated/{ids,banks}.hpp`, and
`spec/generated/manifest.json`. `--check` renders the same bytes in memory
and refuses missing or changed outputs without writing. These are intended
source-delivery artifacts. Regeneration to scratch and byte comparisons,
C/C++ compilation and independent field checks cover all three generated views.
This does not produce RISC-V ELFs or establish ISA acceptance.

For a variant, write a JSON configuration and select a build directory outside
this checkout:

```json
{"parameters":{"soc.dmem_bytes":512},"simulation":{"quantum_cycles":16}}
```

```sh
python3 -B spec/generate.py --config /tmp/variant.json --out /tmp/kalam-build
```

`soc.instances` replaces the complete default list in `manifest.json`; each
record has `name`, physical `ip` kind and integer peripheral `slot` (null for
the required CPU, memories and decoder). Additional peripherals, removal of a
peripheral and relocation to an unoccupied slot are admitted variants. Names
are ASCII dotted identifiers, with physical instances directly under `soc`;
duplicate names, slots and generated C identifier collisions are refused.
The current structural widths/counts and behavioral controls retain their
source defaults. No unsupported variant silently falls back to those defaults.

`configuration.resolve` is the shared build-time identity helper. Sort full
names; serialize non-default chip values as `name=compact_json`, with JSON
keys sorted, UTF-8, explicit types and no trailing newline. Prefix with
`Spec v1.2\nkalam-config-1`, followed by one newline only when records exist.
The complete sorted inventory is a chip value, so adding an all-default IP
changes identity. The full SHA-256 and canonical record list are saved in the
manifest; eight hex digits serve only as display. Actual value/inventory
comparison decides default versus variant. The regmap hash separately pins
source bytes. Simulation controls are reported and excluded from chip identity.
An abstraction selection here is metadata, not admission to an executable view.

## Bank consumer contract

Compile with C++17 and both `-Ispec/include -Ispec/generated/include`; include
`kalam/regs/bank.hpp` and `kalam/regs/generated/banks.hpp`. Construct a bank
from a generated instance descriptor and a core-owned `bank_hooks` object.
Both outlive the bank. IDs live in namespaces such as `kalam::regs::gpio` and
field constants include `spim::CTRL_EN_MASK`, `_SHIFT` and `_WIDTH`.
Descriptors carry access masks, reset kind/value, stored/computed/zero field
sources, enumerated read/write effects, certainty, references, conditional
read provenance, array bindings and structural defaults. They preserve the
source distinction between known zero and a WO action with no storage.

Construction leaves storage invalid; explicit `reset()` initializes only
specified storage. The core resets its computed state separately. `peek`
combines valid stored/computed bits, masks reserved bits and returns a typed
result; WO reads are valid zero. It never creates/consumes receipts or clears
flags. A core returns BLOCKED Q-CNT05 only for the affected HI history; after
reset and after a fresh matching LO snapshot, that HI is specified again.
This history belongs to the counter core, not the generic bank. `decode`
checks operation/shape and classifies holes, subwords and contract errors;
conditional computed-read status comes from `peek`. A hole means a successful
zero/ignore access in the adapter. Peripheral debug writes are refused; debug
reads must not enqueue effects. Byte/halfword/partial-enable peripheral traffic
keeps MAP-03's undefined category.

`plan_write`/`admit_write` are pure. RO writes are successful no-ops and invoke
no hook. Only the core's update phase calls `apply` on an admitted, unchanged
plan; malformed plans throw before mutation. The core owns eligibility,
epoch/edge checking, exact-once receipt consumption, reset cancellation and
conditional ignores such as writes while busy. It skips bank application for
specified ignored writes, while reporting success. The bank neither runs time
nor substitutes an administrative refusal for a specified ignore. WO action
plans carry raw `wdata`; the core masks it using the descriptor fields.

The core's pure `make_receipt` captures the observation at issue. Treat the
returned receipt as immutable; a counter LO receipt carries the matching
pre-increment high half, consumed once at its edge without resampling.
Hardware updates use `apply_hw` on stored fields only; an out-of-storage mask
is a contract error. The core resolves event collisions in its transition
function before applying updates (including external-event priority over W1C
and completion priority over RX_VALID clearing). Bank call order is not an
independent scheduling policy. The bank owns no clock, CPU, memory, CCI broker
or neighboring IP.

These checks establish generation and generic bank semantics. Actual IP
behavior, SystemC/CCI integration, LT/CX scheduling, pin timing, cross-rung
equivalence and RTL-port compatibility remain separate work. The kit's
`rv32i_pkg.sv` is still awaited; this generator supplies only the separately
named register package.
