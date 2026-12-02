# Kalam-SoC execution skeleton — Spec v1.2

This is the composition boundary for the shared RV32I engine's UT and LT
views. It constructs `cpu0`, real CCI parameters, a single chip control frame
and settlement services. The caller binds the CPU's separate `fetch` and
`data` TLM-2.0 initiator sockets. There are no default memory, decoder,
counter or simulation-control replacements. Full IP integration follows the
IP library deliveries. The wrapper checks use explicitly named test fixtures.

`kalam::platform::skeleton("soc", kalam::cpu::rung::lt)` supplies:

| Parameter | Class | Admitted value |
| --- | --- | --- |
| `soc.clock_hz` | spec | 25000000; exact SystemC tick period required |
| `soc.quantum_cycles` | sim | positive unsigned integer, default 1 |
| `soc.cpu0.abstraction` | sim | `ut` or `lt`, matching the constructed view |
| `soc.cpu0.trace_tx` | sim | boolean, default false |

Set CCI broker presets before construction. All parameters carry class,
source, rung, RTL relationship, SoC effect and allowed-domain metadata;
elaboration locks their values and rejects unconsumed presets under this
platform's hierarchy. Other hierarchy roots remain their owners' concern.
CX/RTL cannot be selected on these views. Set a positive `cpu0.run_cycles(n)`
budget before simulation. `result()` exposes completed logical cycles,
retirements, eligible clocks, attempted transactions, stop and error status;
`state()` exposes the architectural state. Use `set_trace_stream` with
`trace_tx=true` for actual transaction records, labelled by rung and cycle.

## Controls and time

`domain.schedule(time, raw_reset_n, raw_boot_hold)` records complete raw
levels at strictly increasing times before execution. The initial raw levels
are reset asserted and boot_hold asserted. The two reset sampling stages
start at zero; both boot-hold stages start at one and reset synchronously
while synchronized `rst_n` is low (RST-04). Controls in cycles 0 and 1 are
`reset_n=false, boot_hold=true`. Each edge evaluates the previous synchronized
reset before updating both hold stages, as synchronous flops do.
A raw event exactly at edge k first samples at edge k+1 and reaches the
second flop at edge k+2, after reset has released. This convention avoids
delta-order races. With `(SC_ZERO_TIME, true, false)`, synchronized reset
releases in cycle 2 and boot-hold in cycle 4, when execution begins.
A later reset pulse also reinitializes both hold stages before release.
Unscheduled/live control changes are refused. Timed reset/hold transitions
bound CPU run-ahead, so no initiator runs beyond a synchronized change.

Cycle c spans edge c to edge c+1. The CPU obtains a valid pre-edge instruction,
prepares the pure ISA issue, then publishes immutable `ctrl(c)` with its
prospective retirement before the data transaction. Legal/aligned retirement
does not depend on load data. Data targets can then consult that frame and
stage effects for edge c+1. `domain` implements the IP library's public
`control_frame` interface and reuses its scripted-history helper. Publication
is sequential and exactly once. Reset/hold and halted cycles issue no fetch
or data request. Halted LT clocks remain eligible (CORE-13).

Instruction fetch is a separate **pure pre-edge IMEM read**, before ctrl(c)
publication; it must require only history through c-1. It carries no KSB read
receipt or side effect. The future memory fetch port must honor that boundary;
binding an ordinary stateful KSB target there is unsupported. No debug
transport, DMI or target probing substitutes for the one normal fetch/read.

UT performs sequential logical steps at SystemC time zero. Those logical
cycle/eligibility statistics do not implement the UT counter abstraction;
that remains the counter IP view's responsibility. LT annotates the start
time of each instruction and advances one period per logical cycle. It waits
at quantum, control, commit-barrier and budget boundaries. It waits **before**
settling registered participants, so inputs delivered within a cycle reach
the IP before one-cycle settlement. Larger quanta retain the disclosed LT
input-interleaving skew. Architectural state can lead kernel time inside a
quantum; inspect it at the bounded pause/stop boundary.

`domain.attach(callback)` registers a participant's idempotent edge settlement
hook. The callback receives logical edge and its nominal time. A UT hook
must use its own untimed view API; an LT hook can call its view's
`settle(time)`. This skeleton wires no IP or mixed-rung graph automatically.
All registered callbacks complete before stop is observed, independent of
which callback first requested stop. Budget exhaustion settles and pauses
the kernel, including when autonomous IP events remain queued.
Kernel process cancellation propagates as SystemC requires; it leaves
`result.done=false` and does not masquerade as a successful bounded run.
These views have one run per construction; resuming a cancelled run is unsupported.

## Bus results and stopping

The wrappers preserve original byte address and width, little-endian payload
data and enabled byte lanes. Lane-positioned CPU store values become payload
bytes; load bytes become the aligned KSB word required by `iss::resolve`.
A load to x0 still makes one read. Forwarding components must pass the payload
and its `kalam::access_status` extension through unchanged.

Both the standard TLM response and typed status must succeed. `hole` is a
specified successful classification (MAP-02/06/07); undefined, blocked,
initiator-contract and model-fault categories end the run with code/question
provenance. They never manufacture an ISA trap or zero load. With a conforming
zero-latency target, failure stops the kernel before the failed cycle's
closing edge; there is no CPU commit or closing-edge drain. Targets that
wait or alter delay violate KSB's no-handshake contract. The wrapper detects
this and fails; it cannot undo time or effects already advanced by a broken
target, and makes no successful-run/counter claim for that case.

`domain.add_commit_barrier(begin, end)` marks a half-open address range
requiring synchronization after the current instruction. This is scheduling
metadata, with no register decode or EXIT behavior in the CPU. The actual
simctl target must synchronously call `domain.request_stop(code)` when its
EXIT effect commits at the closing edge. Its range must be a commit barrier
so an LT CPU cannot execute a following instruction before delivery. The
EXIT store retires normally; all participants, including counters, finish
the closing edge before `sc_stop`. Other participant work remains owned by
the IP cores. The decoded composition below binds the real simctl host ports
and exercises this contract. A commit-guard overload accepts a predicate on
the request; it is frozen at elaboration like range barriers. The platform
queries the decoder's address map to cover every alias of each simctl slot.

## Build and checks

`platform/ip_bindings.hpp` connects the IP views to the execution domain.
Construct one `ip_bindings(domain, sticky_faults)` beside the CPU and IPs, then
call `add` on each concrete GPIO/counter view before elaboration. The IPs,
fault sink and adapter must outlive execution. Duplicate or late registration
is refused; an LT view must use the domain's period and shared control frame.
The platform supplies `generated_identity()` from `platform/configuration.hpp`
when constructing each view. It copies the generated label, full hash and
variant flag. This identifies the generated chip profile; a partial graph
does not establish that the complete chip inventory has been instantiated.

The adapter checks IP configuration refusals and sticky faults before accesses
and at settlement. LT uses the shared immutable frame; publication re-arms the
view's existing event at kernel time, and settlement happens at the real kernel
edge. This preserves a reset's GPIO output edge even during a long quantum.
UT mirrors current published reset/hold through the IP's public APIs before
data access, and reports each closed retirement to the concrete counter view
once. It never applies next-cycle controls at a final stop/budget edge.
UT participants require settlement after every CPU cycle; mixing them behind
a CPU that runs ahead needs a separate adapter. UT's declared counter and GPIO
timing deviations remain the IP views' own reports.
Passing a UT counter as `ut_view_base&` still selects retirement-aware binding;
the adapter checks its dynamic type rather than silently dropping retirements.

## Memory composition and backdoor boot

`memory_platform` in `<kalam/platform/memory_platform.hpp>` extends the skeleton
with real IMEM and DMEM, the participant adapter and a backdoor loader. It is
a partial composition: the caller must bind `cpu0.data` through an implemented
data path to `dmem_view().socket`. It does not supply a decoder, simctl, ELF
parser, session report or complete SoC. The memory integration test supplies
an explicitly limited DMEM forwarding fixture for that connection.

Install CCI presets before construction. The root is `soc`; `soc.imem_bytes`
and `soc.dmem_bytes` default to the generated profile, are passed to the real
memory constructors and lock at elaboration. Memory sizes and clock must
match that profile. A changed size needs a regenerated profile; a default
identity cannot describe a different array. Validation repeats at elaboration
so a parameter write after construction cannot silently contradict the graph.
The quantum must still match the scheduler constructed from its preset.

Call `loader.stage(words)` once before elaboration with the complete vector
of `{byte_address, value}` IMEM words. It copies and validates the whole vector:
alignment, range and unique addresses. Staging writes no memory and performs
no reset. Failed validation leaves staging available; a successful stage is
immutable and single-use. ELF decoding and segment coalescing remain external.

The fixed backdoor script releases reset while keeping hold, loads in cycle 3,
then releases synchronized hold in cycle 5. Cycles 0 and 1 have reset applied;
cycles 2 and 3 supply the required consecutive reset-free held frames. Before
cycle 3 publication the CPU synchronizes to its real opening edge at LT,
including with a quantum greater than one. The loader publishes no frames and
changes no script: it writes after the domain's current held frame is published,
through the CPU's existing fetch connection using debug transport. UT uses the
real view's reset-then-hold lifecycle and remains at kernel time zero.

Each load writes four enabled bytes once. The memory's debug API
reports completion by byte count and leaves standard response status incomplete.
The loader also rejects explicit standard/typed failure, sticky faults and any
kernel-time advance. A failed load aborts before execution. The whole-run CPU
budget includes initialization, loading and hold; exhausting it before loading
does not invent execution. A later reset erases memory and does not replay boot.
`loader.completed()` records the historical completion of the load transaction,
not the continued validity of its bytes after a later reset.

```sh
$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3 -B \
  tests/platform/run_memory_checks.py --build-dir /tmp/kalam-memory-build
```

This checks actual CPU fetches, word/byte/halfword DMEM accesses, reset/hold,
staging and loading refusals, budget handling, generated profile consistency,
and a compiled variant with 256-byte IMEM and 512-byte DMEM. The transport fault probes use a
real IMEM with deliberately short, typed, standard-error or time-advancing
completion. The proof requires exact test names/commands, fresh successful
JUnit results, SDK/source pins and assertion-producing header mutations.
Its receipt is `platform-memory-result.json`. An architectural halt or budget
completion here is not a firmware PASS or a committed SIM-01 EXIT.

## Decoded partial composition

`decoded_platform` in `<kalam/platform/decoded_platform.hpp>` extends
`memory_platform` with the KSB decoder, GPIO, counters and simctl. The
CPU fetch connection stays on real IMEM. Its data connection goes through
the real decoder to DMEM or the selected peripheral. One shared control
frame and participant adapter drive all the UT or LT views. This graph
contains no forwarding test fixture and adds no address decode to the CPU.

The generator emits `peripheral_banks`, an array of bank-descriptor pointers
from the resolved inventory. The platform uses that table for slot occupancy
and physical instance names, and a registry of IP constructors for
available models. Moved and additional GPIO/counter/simctl instances follow the
regenerated profile. DMEM aliasing uses its own generated size.

An occupied slot whose IP has no registered model remains occupied. A
failure-only connection at that slot returns standard and typed
`IP_NOT_IMPLEMENTED` errors, supplies no device data, and advances no time.
It is not an IP view and has no simulated device behavior. The platform
exposes `unavailable_peripherals()` so a future session can disclose the
partial inventory. Access to an unavailable model ends the CPU run as an
integration error; it does not return the successful zero of an unmapped
slot. Actual empty slots and the IMEM LSU region use the decoder's own
specified unmapped response. The default inventory still has unavailable
SPI/I2C models. ELF/session APIs, complete inventory and independent ISA
acceptance remain separate work.

```sh
$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3 -B \
  tests/platform/run_decoder_checks.py --build-dir /tmp/kalam-decoder-build
```

This checks real data routes, address aliases, byte enables, ignored
unmapped stores, counter pre-edge reads/retirement/halted clocks,
reset/hold, output timestamps and explicit unavailable-model failure.
A compiled variant uses distinct memory sizes, moves GPIO0 and adds GPIO1;
both instances receive real bus accesses. The proof checks exact test
names/commands, fresh successful JUnit, SDK/source pins, and isolated
assertion-producing faults. Its receipt is `platform-decoder-result.json`.

## Simulation control and stopping

Each generated simctl view binds to `console_output` and `exit_control` from
`<kalam/platform/simulation_control.hpp>`. The real IP owns word-only register
admission, low-byte PUTC, full-width EXIT and reset cancellation. The host
endpoints apply those delivered events at their annotated kernel time.
Equal characters remain separate events, including zero bytes. `console`
writes to the constructor's optional output stream (default `std::cout`);
both endpoints retain value/time records through `events()`.

`exit` preserves the first committed code and requests domain stop. It never
calls `sc_stop` inside an IP callback. The CPU retires the EXIT store, then
settles every participant, including both counters, before stopping. A guard
queries the decoder's map for every simctl window, so alias addresses, moved
slots and additional instances get the same closing-edge synchronization.
No register decode is added to the CPU. The endpoints drain due events at
final settlement, and future annotated events cannot print or stop early.

A stopped run with exit code zero is a SIM-01 pass; a stopped run with a
nonzero code is a SIM-01 fail carrying all code bits. ISA halt, budget
exhaustion and transport/model failure have distinct existing result fields
and do not become a successful EXIT. A reset before the instruction erases
the program under Spec v1.2; no boot replay or EXIT is invented.

```sh
$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3 -B \
  tests/platform/run_simctl_checks.py --build-dir /tmp/kalam-simctl-build
```

The native tests run a real loaded CPU program through the memories,
decoder, GPIO, counters and simctl at UT/LT quantum 1/16. They check repeated
PUTC, write-only/hole reads, EXIT pass/fail, aliases, hold/reset, counter
increments on the final edge and canary instructions that must never run
after EXIT. Separate probes check annotated host timing and an actual LT
simctl write admitted in the first reset cycle: the real reset cancels it
before the production stop handler sees an event. That external-initiator
probe is not an instruction issued by the reset-suppressed CPU. Annotated
host timing checks rely on the real host wakeups. A separate closing-edge
probe reaches its deadline before those wakeups execute and verifies that
the production root's final settlement drains console and EXIT exactly once.

The compiled variant has distinct memory sizes, moves simctl0 and adds
simctl1; both real instances can terminate the run through an alias. Exact
CTest names/commands, fresh successful JUnit, SDK/source pins, accounting
negatives and compiled assertion-producing faults gate the receipt
`platform-simctl-result.json`. This proves real CPU EXIT/PUTC on the
configured graph; it supplies no ELF loader, session report, complete
peripheral inventory, independent ISA reference or CX/RTL result.

The real-IP integration check is separate from the fixture-only wrapper check:

```sh
$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3 -B \
  tests/platform/run_ip_checks.py --build-dir /tmp/kalam-platform-ip-build
```

It constructs the real CPU, GPIO and counters, and checks UT/LT reads,
retirement, halted clocks, reset/hold, output timestamps and final settlement.
Instruction fetch, forwarding of the two peripheral windows and an explicit
stop callback are test fixtures. They provide no memory, KSB-decoder, simctl,
ELF or firmware acceptance result. The stop check exercises the domain's
closing-edge contract, including a callback that requests stop before the IP
settlement callback; it does not implement SIM-01 EXIT.
The command checks the exact CTest names and commands, fresh successful JUnit
results, SDK dependencies, default/variant generated identity in compiled
consumers, stable source/library pins and isolated assertion-producing faults.
Its receipt is `platform-ip-result.json`.

```sh
$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3 -B \
  tests/platform/run_checks.py --build-dir /tmp/kalam-wrapper-build
```

The top-level build consumes `cmake/KalamSystemC.cmake`, the admitted CMake
4.4.5 / SystemC 3.0.2 / CCI 1.0.2 route. `kalam_cpu_views` and `kalam_platform`
are interface targets over the plain `kalam_iss` library. The SystemC code is
inline in headers. A pre-compilation target projects the actual wrapper
consumer's compile command, unchanged, into the G1 dependency
auditor. Each native consumer gets its own projection and report under
`consumer-header-audits/<source-sha256>/`, where the key hashes its canonical
absolute source path. Concurrent consumers never share a command file or
report. Each projection preserves the original compile-command entry;
`header-audit.json` records the compiler/dependency evidence. Thus every
new SystemC header is compiled and audited in this consumer. The
auditor selects a `main.cpp` translation unit; this adapter keeps that
constraint. Each additional consumer needs its own dependency audit. Existing IP/device build
directories and their test directories are consumed when present; their
implementation, tests and review remain with their owners.

```sh
$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3 -B \
  tests/platform/run_header_audit_checks.py --build-dir /tmp/kalam-header-audit-build
```

This forces the native consumers to finish writing their projections before
the real SDK auditor reads them. Each consumer must retain its own command.
The proof expects six native consumers plus the debug session test when
that target is built. It also rejects missing critical and same-version host headers,
then makes four clean full-root builds at `-j8`, checking a separate audit
report for every expected native consumer in each. The final configured CTest suite must run and pass without
skips. Outputs must stay outside the source tree; each parallel build needs
a fresh directory. `header-audit-result.json` is written only after all
checks pass. This covers separate native consumers in one build, without
serializing their audit targets or changing the dependency auditor.

The root also consumes `models/`, `rtl/`, `adapters/verilator/`,
`adapters/ksb_pins/`, `vp/` and `fw/` after defining the CPU/platform targets,
then `tests/rtl/`, `tests/vp/`, `tests/fw/` and `tests/debug/`. Each directory supplies its own
`CMakeLists.txt`; an absent file is skipped. When present,
`cmake/KalamVerilator.cmake` is included after SDK selection and before child
builds. Its implementation and tool admission belong to the RTL build owner.
Errors in present modules/child builds propagate to the root configure.

The runner builds this consumer and selects the `wrapper` and `build-hooks` CTest labels.
Before execution it checks the exact selected test names against its explicit
required inventory. After execution it checks the JUnit record for that same
set and requires every case to have run and passed. Missing, extra, disabled
or skipped cases refuse the proof. A stale JUnit file is removed before the
check. `wrapper-result.json` records the expected and executed sets and the
JUnit digest; it is written only after the complete proof succeeds.
The runner
then refuses direct host CMake, missing critical headers, same-version host
headers, a loaded host kernel and a relocated CCI library. Live views check
header/runtime versions and canonical loaded library paths at elaboration.
This covers accidental host selection on a supported Linux machine, not
hostile library injection or another platform. Existing G1 files are unchanged.

`tests/platform/test_build_hooks.py` configures the real root with explicit
CMake-only child fixtures. It checks each optional path alone, all together,
missing/empty paths, module ordering and broken-present refusals, then builds
the fixtures' custom targets. These fixtures prove root build discovery and
target reachability; they execute no CPU/IP behavior or RTL model.

`tests/platform/test_ctest_inventory.py` configures small CMake-only fixtures
and runs the real CTest inventory/execution checks. It covers missing hook
registration, a renamed hook label, selection of only the wrapper label,
a missing wrapper case, an unexpected selected case, empty selection,
disabled/skipped/failed required cases, substituted wrapper/hook commands
and the recorded successful set. Selected commands must match the actual
wrapper binary and case, or the managed Python and named proof script.
These fixtures exercise proof accounting, without executing CPU/IP behavior.

The functional fixtures test UT/LT quantum 1 and 16, two forwarding hops,
read effects including x0, byte/halfword payloads, misaligned LW/LH/LHU, halted
clocks, synchronized reset/hold including asserted initial hold for cycles
0 and 1, raw defaults with no scheduled event at UT and LT quantum 16, the
first raw event after time zero, typed/standard failures, missing responses,
target latency, a real scheduled input, configuration refusals and frozen
history. Fixture stop behavior checks the scheduling contract; it does not
establish real memory/decoder/counter/simctl equivalence. No full SoC PASS,
ELF loader/CLI, chip identity report, device-mixing validation, CX/RTL or
independent-reference acceptance is claimed. The ISA reference gate remains
blocked on an admitted reference; supplied kit-dependent tests remain pending.

The same command runs thirteen isolated header mutations and requires a real
assertion failure from each: duplicate read, ignored typed failure, wrong
store lane, omitted stop barrier, omitted data control frame, ignored control
boundary, settlement before the kernel wait, a wrong initial control frame,
a wrong published initial hold, wrong raw reset default, and either hold
stage's missing reset or failure to reset on a later pulse. Compiler failures do not
count as caught faults. All builds, negative probes and mutations stay in
the selected build directory or temporary scratch; sources and SDK stay fixed.
