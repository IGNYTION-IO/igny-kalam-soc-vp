# Kalam-SoC platform interfaces

The platform supports backdoor-loaded UT and LT runs through the session
below. The RTL integration sections describe the planned interfaces. See the
[execution skeleton](README.md) for the platform composition.

Authority: Spec v1.2.1 CORE-01..13, KSB-01..05, MEM-01..04, MAP-01..07,
RST-01..03, TOP-03 and SIM-01. Existing register/configuration generators,
the shared ISS and the IP library retain their responsibilities.

## Runner-facing session

The runner owns command-line/TOML parsing, ELF parsing, firmware build
provenance and host exit-code mapping. The platform owns SystemC composition,
clock/control publication, admission to the boot window, execution and final
settlement. The platform receives decoded words; it does not parse ELF files.

Link `kalam_platform_debug_session` and include
`<kalam/platform/debug_session.hpp>`. For a plain run, use the same session
with `stop_on_attach=false` and an empty endpoint. The runner supplies a
sink with an empty `stopped(const riscv::debug::stop_record&)` method. This
mode opens no connection and requires no call to `target()`.

1. Register a CCI broker and install presets. Select `cpu::rung::ut` or
   `cpu::rung::lt`, with `soc.quantum_cycles=1` and the matching
   `soc.cpu0.abstraction` if that parameter is preset.
2. Construct `kalam::platform::debug_session::make({rung, cycle_budget, false, {}}, putc)`
   on the SystemC owner thread. The budget is positive. `putc` is a caller-owned
   `std::ostream` that outlives the session. Use an `std::ostringstream` to
   capture the firmware's PUTC bytes for the runner's report.
3. Call `session->stage_imem(words)` once with decoded little-endian IMEM
   words. Call `session->advance(sink)`, then `session->report()`. While the
   phase is `running`, repeat on the same thread. A plain run should reach
   `finished`. If it parks, treat that as a driver error.
4. Read `report.completion` as `exited`, `budget`, `halted` or `failed`. An EXIT carries
   the full firmware value in `report.stop->exit_value`. Budget exhaustion
   carries no EXIT value. When `report.cpu` is present, `cycles` gives the
   whole-run count and `retired` gives instret. Report failure from
   `report.detail`. The captured bytes remain available on every outcome.

A session runs plain when the plan disables attach and supplies no debug
endpoint. Calling `target()` before an architectural halt opts into debugger
behaviour for the remainder of the session. With attach, a debug endpoint or
an acquired target, the halt is a resumable parked stop.

A plain CPU halt finishes the session and publishes one terminal
`target_halt` stop with no EXIT value. `report.halt` contains the typed
`cpu::halt_reason`, the faulting PC, settled instret and the snapshot's
`cycles` value at the closing edge of the halting instruction, including when
that edge reaches the cycle budget. Cycles count from zero and include reset
and boot. The settled `report.cpu` snapshot remains
available and `report.detail` is empty. `report.stop->target_code` spells the
cause as `ecall`, `ebreak`, `illegal`, `misaligned_load`, `misaligned_store`
or `misaligned_target`. These are platform cause codes. The kit comparison
uses status, PC and instret.

One session and one SystemC elaboration are supported per process. A session
is single-use: staging is accepted only before execution, and a second run or
a post-start preset change is refused. Destruction follows kernel completion.
Backdoor boot requires exactly one successful staging transaction; staging
again is refused. Construction-time configuration and staging refusals are
reported as exceptions. If elaboration refuses the configuration on the
first `advance`, `report()` gives completion `failed`, with `detail` set and
no stop or CPU snapshot. Pre-run reports leave stop and CPU values empty.

Before construction, the runner registers one CCI broker and installs its
validated presets. The session uses that broker and the existing per-instance
CCI parameters. No second configuration store or private broker is introduced.
The platform rechecks composition/profile consistency and refuses unconsumed
presets under `soc`; the runner rejects unsupported application settings too.
Values lock at elaboration. A missing required IP/backend/source is a refusal,
never a fixture substituted into the production composition.

The budget counts whole-run logical cycles, including bootstrap, reset/hold
and halted clocks. UT keeps kernel time zero and reports these as logical
steps; its counter IP retains the instruction-based abstraction. LT/RTL
report kernel ticks, tick resolution, period and settled edge separately.

## Debug binding integration

`kalam_platform_debug_session` is available when the decoded platform and
both debugger libraries are present. Its entry point is
`kalam/platform/debug_session.hpp`. The caller installs CCI presets,
selects UT or LT with quantum 1, provides the original positive cycle
budget and stages decoded IMEM words. Before starting, the caller can read
the session's target description and construct its protocol session. The
optional endpoint in the plan describes the caller-owned listener.

Call `advance(stop_sink)` on the SystemC owner executor. A call goes
through the debug binding's gate driver. It reports running, a parked
stop, or completion. A parked stop is sent to the sink once per sequence.
Poll it without advancing time, or arm it with the target's `resume` and
call `advance` again. A terminal report distinguishes full-width committed
EXIT, budget exhaustion and failure. The CPU snapshot is the last settled
one when the binding can supply it. A kernel or host-driver error without
a settled stop has a diagnostic and no fabricated snapshot. The report is
committed before notifying the stop sink. A sink exception propagates to the
caller with the settled report still available. ELF parsing, socket lifecycle
and host-code mapping remain with the runner.

After the previous client's cleanup, call `session->renew_stop_token()` on
the SystemC owner executor before constructing a replacement protocol session.
The current stop must be parked and unarmed. The call invalidates the old
token and any pending preview, then refreshes the target and session reports
with the new revision of the same stop sequence. It consumes no simulation
time and publishes no extra stop.

The gate drains current-time activity, settles the current published edge
and drains again. A settlement callback may therefore be asked to settle
the same edge more than once. It must consume only new work and preserve
already committed effects. The session uses the binding's existing
settlement path. The boot loader still requires LT kernel time in the
load cycle, at or after its opening edge and before its closing edge.

## Combinational CPU blocks

The session accepts optional adder, branch comparator, ALU and immediate
generator backends from `<kalam/cpu/blocks.hpp>`. The caller owns the backends
and calls `session->bind_blocks(adder, comparator, alu, imm_gen)` before the
first advance. The trailing ALU and immediate-generator arguments default to
null. Pass null for any backend omitted from the build.

Set `soc.cpu0.core.alu_adder.view`, `soc.cpu0.core.br_cmp.view`,
`soc.cpu0.core.alu.view` and `soc.cpu0.core.imm_gen.view` before construction.
Each accepts `model`, `rtl` or `shadow` at UT and LT and locks at elaboration.
`model` is the default. Elaboration refuses a request for an unavailable
backend. The ALU's model side uses the selected adder for ADD and SUB. An ALU
in RTL mode supplies its own adder and bypasses the platform adder hook.

Both RTL modes use the backend result. Shadow also compares the result
with the model on the same inputs. At the first difference, the session
reports failure with detail beginning `SHADOW_MISMATCH`, followed by the
block and port, RTL and model values, the zero-based CPU cycle (including
reset and boot), and the PC in eight hexadecimal digits after `0x`.
The rejected instruction does not perform a data access or retire. A debugger
preview can compute the result without reporting a failure before the
instruction is released.

## Backdoor loading lifecycle

The runner validates ELF architecture and segments against the resolved
Harvard profile. It stages aligned, in-range IMEM words. Misaligned,
overlapping or out-of-range staging is refused before any execution. No load
address is silently aliased, truncated or redirected to DMEM. ELF decoding,
padding/coalescing segments into words and unsupported initialized-data
diagnostics remain with the runner.

The backdoor boot policy runs these phases in order:

1. Assert reset and hold; establish initialized state through the real views.
   Release reset while keeping hold asserted.
2. Reach a load cycle `c` for which **both** `ctrl(c-1)` and `ctrl(c)` have
   `rst_n=true` and `boot_hold=true`, after a real initialization/reset step.
   This is the memory library's backdoor admission window.
3. At LT, park the initiator at a boot barrier: settle through edge `c` using
   earlier frames, publish the held current frame with `retire=false`, then
   load without advancing to edge `c+1`. At UT, call the memory's `reset()`
   **then** `set_boot_hold(true)` before loading, as its public contract requires.
4. Apply each IMEM word once through the memory's debug transport, four
   enabled bytes at a word-aligned offset. A short transfer or typed failure
   aborts boot; no instruction executes from a partial image. Repeated
   observation/reporting does not replay writes.
5. Release hold through the platform's control protocol, preserving memories.
   Timed release must be planned before run-ahead, with all initiators bounded
   at the barrier. It cannot be inserted behind published/executed history.
   The first permitted instruction fetch is from PC zero after synchronization.

Loading at elaboration or in the first held cycle is not admitted. No reset
that would erase the loaded image is inserted between load and execution.
The initial implementation may use a fully predeclared boot-control script;
interactive control changes remain unsupported until their barriers exist.
Other boot policies, including real SPI boot, require their own implemented
path and admission; this contract supplies no synthetic SPI completion.

## Completion and detailed report design

The completion kind distinguishes a committed EXIT, budget exhaustion, a plain
CPU halt and a framework or model failure. The runner maps those outcomes and any
configuration or staging exceptions to host exit codes. Only EXIT with
value zero represents firmware success.

EXIT is an ordinary retiring store. The composition registers the simctl
range as a commit barrier, and the real target requests stop when its effect
commits. Every participant, including counters, finishes that closing edge
before stop/reporting. Budget exhaustion settles its valid final boundary.
On failure, report the last fully settled edge and any virtual lead; do not
drain a failed instruction's prospective closing edge or present speculative
state as a settled SoC result. A broken target that already advanced kernel
time cannot be rolled back or reported as a successful run.

The planned detailed runner report includes:

- the effective profile, regmap/source identity, full configuration digest,
  canonical records and default/variant label;
- each constructed component's full name, actual rung and selected model or
  student view, plus deviations and unsupported scope;
- effective CCI values with class/default/source metadata, separately from
  simulation options;
- CPU PC/register/halt state, logical cycle/retirement counts, settled time,
  completion/EXIT value and typed diagnostics with component, code and question;
- each IP's own statistics object, aggregated without recomputing its values;
  PUTC records from the real simctl path and runner-supplied firmware provenance.

Chip identity comes from the shared configuration helper and matching
generated profile; the session checks it against actual chip values and
inventory before supplying it to IP views. Rung, model/student choice,
quantum, tracing and stimulus do not change chip identity. Unsupported chip
profiles are refused; a default label is never attached to mismatching
runtime values. Extending the helper's admitted domains is separate work.

## CPU factory and stable hierarchy

The platform owns the composition point `make_cpu_endpoint`, called while
the parent `soc` hierarchy is active, after presets are installed and before
simulation. It constructs exactly one physical CPU instance, **`soc.cpu0`**.
The physical inventory name/kind stays `soc.cpu0`/`rv32i` across UT, LT and RTL.

UT/LT use the shared ISS views. The RTL provider supplies a CPU endpoint at
that same name, with its generated core wrapper beneath **`soc.cpu0.core`**.
`soc.cpu0.abstraction` selects the backend; the proposed RTL whole-core
selector is `soc.cpu0.core.view = model | student`. Sub-block selectors,
when structural sources exist, descend from that core. These are SystemC/CCI
hierarchy names, not invented SV ports. Only constructed, implemented
selectors are admitted; an unknown selector or missing source is refused.

The provider receives the platform clock/control context, shared execution
services and report attachment point. It owns the concrete generated wrapper
and KSB pin adapter; the platform owns their lifetime and external bindings.
Selecting RTL does not implicitly execute a second ISS. A later explicit
shadow-checking mode would be reported separately and would not add a physical
CPU to chip identity. Exact C++ endpoint declarations follow the reviewed
source port list and provider implementation; no SV pin signature is frozen
by this document.

## Shared timing and endpoint boundary

The timed platform owns one 25 MHz `sc_clock` and one two-flop synchronizer
per raw reset/hold control. UT has no clock binding. The clock phase aligns
with the current execution domain: time zero is the origin; active closing
edges `k >= 1` occur at `k * period`. The first active edge is one period
after the origin. A provider creates no private clock or synchronizer.
Mixed rungs require implemented adapters and run with the most detailed
component's timing. A UT target in that composition still reports UT and
its timing deviations; a clock binding does not establish cycle accuracy.
Unsupported mixes are refused.

Raw defaults before the first event are `reset_n=false`, `boot_hold=true`.
The reset stages start at zero; the hold stages start at one (RST-04).
Synchronized reset is asserted and hold is high in cycles 0 and 1. At each
edge, both hold stages reset to one if the previous synchronized `rst_n`
is low; otherwise they shift raw hold over two clocks. Raw events sample
**strictly before** an edge; an event exactly on an edge first samples on
the next edge. Simultaneous raw reset release and hold release at time zero
therefore releases synchronized reset in cycle 2 and hold in cycle 4.
This default also applies to runs with no time-zero event.

Cycle `c` spans edges `c` to `c+1`. Timed core inputs during that cycle are
the already-synchronized `ctrl(c)` levels. At edge `c+1`, RTL must see these
old levels; the platform drives the next cycle's signal levels only in the
following update phase. The edge-indexed frame is authoritative, so process
registration order cannot select a different reset/hold value.

The logical endpoint contract is:

| Boundary | Required behavior |
| --- | --- |
| Fetch | Separate pure IMEM read, aligned word, before current-cycle retirement publication; requires history only through `c-1`. Preserve MEM-01's fetch aliasing. No KSB receipt or side effect. |
| Data | Standard TLM-2.0, original byte address/width/enables and shared typed status. The decoder handles the Harvard/map rules; it never routes LSU accesses to IMEM. |
| Retirement | One stable prospective intent per cycle, prepared from valid pre-edge instruction/result. Publish through existing execution services before any observer advances to `c+1`. Reset/hold suppression takes priority. Missing/late publication is a model failure, not inferred `false`. |
| Closing edge | Consume admitted read receipts and stores exactly once, with the IP's reset/cancellation priorities; then settle all participants before pause, EXIT or final report. |

An RTL combinational fetch/decode/data chain may evaluate several times.
Its adapter must use pure peeks while values settle, then create/consume the
single real access/receipt for the valid cycle. It must not call side-effecting
`b_transport` for every delta change or infer retirement from post-edge PC.
The supplied core/port specification must establish how the provider obtains
fetch, request, halt and retirement evidence. Until that source exists, the
logical boundary above does not authorize fabricated RTL pins.

## Implementation gates

The contract requires real memory, decoder and simctl integration, the boot
barrier/lifecycle extension, configuration-identity admission and the concrete
endpoint API. None is implemented by this document. RTL binding additionally
requires the supplied port list and package; an independently wrapped probe
does not establish a Kalam CPU interface. Implementation must test boot-window
admission, raw defaults, repeated-use refusals, exact test inventory, typed
failure propagation, EXIT/counter settlement and identity consistency before
the runner advertises a runnable preset.

The optional fifth `bind_blocks` argument is a caller-owned `cpu::pc_unit_rtl*`.
The CPU selects it through `soc.cpu0.core.pc_unit.view`, locked at elaboration
with default `model`. An RTL or shadow selection refuses `make` with
`stop_on_attach` or an endpoint, and refuses `target()` before enabling resumable
halts. Plain sessions use the ordinary execution gate with the selected backend.

### Program counter execution

The PC backend advances one logical clock for each committed CPU cycle,
including held and halted idle cycles. Previews and discarded issues produce
no clock edge. The interface uses C++ types.

In RTL and shadow views the block's PC drives fetch, AUIPC and reported PCs.
Fetch uses the aligned word address while reports retain the raw PC.
The CPU owns the architectural halt latch. A faulty `halted_o` is observable
through shadow comparisons. Shadow compares `pc4_o` and `misaligned_o` before
data access, then `pc_o` and `halted_o` after the committed edge. A closing
difference preserves the cycle's effects and counts and ends the run after
settlement, taking priority over EXIT, budget, halt and user stop on that cycle.

After an attachment-capable session or `target()` admits a debugger, the CPU
checks the selected view again at the end of elaboration. A subsequent change
to RTL or shadow is refused before execution.
