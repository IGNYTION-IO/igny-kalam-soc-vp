# Kalam RV32I instruction semantics — Spec v1.2

`iss.cpp` implements shared instruction semantics: the 37 RV32I forms plus
Kalam's FENCE and halt rules. `include/kalam/cpu/views.hpp` adds SystemC UT
and LT views; [the platform skeleton](../platform/README.md) supplies their
execution services. The instruction engine remains independent of SystemC.
The views have bounded runs and explicit fetch/data bindings; ELF loading,
full IP integration, CX and supplied-ISA-test acceptance remain pending.
Memory, counters and simulation control belong to their IP cores; this engine
owns only the CPU's architectural registers, PC and halt state.

Authority: Spec v1.2 CORE-01..13, KSB-01..04, MAP-04 and RST-01..03, with
the [RV32I 2.1 instruction semantics](https://docs.riscv.org/reference/isa/v20260120/unpriv/rv32.html)
and [normative instruction encodings](https://docs.riscv.org/reference/isa/v20260120/unpriv/rv-32-64g.html).
Kalam's stricter CORE-08/09/12 rules control FENCE and unsupported encodings.

## Consumer boundary

Compile with C++17 and `-Icpu/include`; include `kalam/cpu/iss.hpp` and link
`cpu/iss.cpp`. The core is independent of SystemC and generated register
addresses. Its views expose standard TLM-2.0 interfaces to the platform.
`memory_request` below is internal CPU evaluation data, not an IP bus protocol.

1. Construct `kalam::cpu::iss`. Its state is labelled uninitialized until a
   reset. Execute `reset()` only as an explicit reset transition, or commit a
   cycle prepared with asserted reset/hold. Both clear PC, all 32 registers
   and halt state. Inputs are already synchronized by the platform. There are
   no private CPU reset/hold synchronizers.
2. `prepare(instruction, control)` is pure. It samples the current registers
   and PC, validates the exact encoding and alignment, and returns an `issue`.
   The issue exposes a prospective retirement flag, halt reason and at most
   one load/store request. Read and write are never simultaneously active.
   No target is called and no state changes.
3. Supply a valid complete **aligned KSB read word** to `resolve(issue, word)`
   for a load. Resolution extracts/sign-extends the addressed byte/halfword.
   A load to x0 still requires its bus access and read receipt. For other
   instructions use `resolve(issue)`; an unexpected word is a contract error.
   Repeated preparation/resolution is pure, so settling cannot consume a read
   effect or repeat a store. Model/undefined-access failures belong to the
   adapter outcome, never an invented architectural trap or a sentinel zero.
4. The wrapper owns the real targets and scheduling. It obtains the valid
   pre-edge result, publishes the agreed immutable control/retirement frame
   before any observer advances to the closing edge, stages any target receipt
   and store, and obeys reset priority and cancellation. It must not advance a
   target to that edge merely to obtain a combinational read value.
5. `commit(retirement)` applies the CPU transition once at the closing edge.
   Its `edge_result` describes retirement, PC and any actual non-x0 register
   write. `clock_eligible` is true for running and halted clocks and false
   during reset/hold; timed counter IPs consume the shared control frame,
   not a duplicated CPU counter. The UT counter abstraction remains a view/IP
   responsibility. The engine contains no CYCLE or INSTRET storage.

Issues/retirements have private contents and an owner/generation token.
Committing an issue, resetting the core or taking a hold/reset transition
invalidates older issues and retirements. Foreign/stale/replayed tokens throw
`std::logic_error` before mutation. This token is a CPU-state generation,
not an IP's reset epoch or a global edge number. Actual adapter/IP receipts
still need their independent edge, epoch and exact-once checks.

The KSB-04 reading is explicit: **no request in any cycle whose synchronized
reset is asserted or boot_hold is set, including the first asserted cycle**.
Preparation ignores even a load/store word in those cycles. Commit clears the
PC/register file. Release permits the instruction at PC zero on the next
execution clock. This does not clear a peripheral or memory. If reset wins
while an older issue exists, reset invalidates that token; the platform drops
its matching target effects rather than trying to replay it.

The halting-load reading is conservative: misaligned LW/LH/LHU issue **no
data read request** on the halting cycle. CORE-09 explicitly forbids writes;
KSB-04's halted suppression and KSB-03's read side effects motivate extending
that suppression to the halting read. A misaligned read therefore cannot
consume RXDATA or latch a counter snapshot. The wrapper test covers this
boundary through two forwarding hops. Carry this reading into the RTL
comparison when the supplied kit arrives.

Arithmetic uses unsigned wrapping operations; signed comparisons and arithmetic
right shifts do not depend on implementation-defined signed conversions or
signed overflow. JALR clears target bit zero before checking four-byte
alignment and samples rs1 before writing rd. Untaken branches ignore target
misalignment. Illegal/misaligned instructions, ECALL and EBREAK halt before
any register or memory write, retain the PC and never retire. Subsequent halted
clocks issue nothing; reset/hold clears the halt. All FENCE words with
opcode 0x0f/funct3 0 are successful no-ops; FENCE.I and other SYSTEM words
are illegal.

The request keeps the original byte address and width. Store `wdata` is already
placed on the enabled byte lanes; reserved lanes are zero. The adapter/decoder
must preserve the original access width when classifying MAP-03 peripheral
subwords. MAP-02/06/07 decoding, Harvard separation, memory size/aliasing,
computed reads, receipts and actual store commit belong to the platform and
IP library. This core alone does not prove those behaviors.

EXIT is an ordinary store to this engine, so it retires and is clock-eligible.
The simctl IP and platform end simulation after its closing edge, after the
counter increments. The CPU never terminates a host process or recognizes a
hardcoded simulation-control address.

## Checks

Use the igny foundation Python and the host C++ compiler:

```sh
python3 -B cpu/run_checks.py --cxx /usr/bin/g++
```

The local command compiles/runs the semantic suite with AddressSanitizer and
UBSan, checks 393,216 words against a separate match/mask legality table,
and runs 13 isolated production-code mutations. It covers all 37 named forms,
FENCE, x0, overflow, signed/unsigned comparisons, shift amounts, immediate
sign extension, backward/large jumps/branches, JALR, load extraction, all byte
lanes, misalignments, strict halts, ordinary EXIT retirement, pure planning,
unready state, reset/hold and stale/foreign/replayed issues. LeakSanitizer is
disabled because the traced sandbox cannot run it; no leak-check claim is made.
The trace program uses test-only RAM, never substituted for missing IPs.

## Independent-reference gate: currently BLOCKED

```sh
python3 -B cpu/run_checks.py --cxx /usr/bin/g++ \
  --riscv-tools /path/to/managed/riscv-none-elf-gcc/tool_bin
```

The extra gate first qualifies GNU's installed simulator with small normative
probes. The managed 14.2.0 tool bundle contains GDB 15.1; with `--model RV32I`
it produces these wrong results:

| Probe | Required | Observed GNU result |
| --- | --- | --- |
| SRLI 0x80000000 by 1 | 0x40000000 | 0xc0000000 |
| SRL 0x80000000 by 1 | 0x40000000 | 0xc0000000 |
| JALR at PC 16 to address 25 | PC 24, link 20 | PC 25, link 20 |

`tests/cpu/reference.py` reproduces them in memory/build scratch, emits
`REFERENCE_BLOCKED` and exits **2**. It never changes the ISS to match the
defects or converts that gate into PASS. Explicit simulator model selection
does not fix them. Further stepping at an odd target also aborts inside GNU's
simulator, so the minimal qualification stops immediately after that result.
The local suite separately checks the required results and passes.

Once a managed reference passes qualification, the prepared harness assembles
50 deterministic seeds, compares PC and all 32 registers after 256 steps each,
and compares the final 256 bytes of test DMEM. Programs contain every RV32I
form, then randomized arithmetic, memory and control flow. No candidate or
reference binaries are bundled in the product. **That 50-seed comparison has
not run successfully.** Its success path still needs execution with a qualified
reference. Tool readiness is for its owner; there is no unmanaged fallback.

The supplied adapted rv32ui tests, ELF identities and full CI/SoC acceptance
remain pending alongside IP integration and the complete platform runner.
The pinned CCI SDK is exercised by the separate wrapper checks. A local
ISA-engine result alone establishes no LT/CX timing or firmware-run result.
