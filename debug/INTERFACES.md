# GDB Remote Serial Protocol and Kalam-SoC binding

This document describes the protocol and its interface to the SystemC
CPU binding. The reusable server, CPU binding and platform debug session
are available. Runtime firmware loading and debugger startup through a
runner require integration. The CPU binding exposes read-only memory access.

Spec v1.2.1 governs the Kalam-SoC behavior. The
[platform session interface](../platform/INTERFACES.md) describes
composition, boot, execution budgets, settlement and reporting.

## 1. Components and dependency direction

| Surface | Responsibility | Allowed dependencies |
| --- | --- | --- |
| `debug/rsp/` | Wire codec, RSP commands, all-stop hart selection, stop replies, descriptor-driven target XML/memory-map generation, monitor grammar and TCP transport | C++ standard library; an OS transport adapter; the abstract target contract below |
| `debug/kalam/` | Implements that target contract over the local CPU interface; SystemC host dispatch, time/phase admission, memory routing, CCI inspection and report translation | `debug/rsp/`, the CPU, platform and IP interfaces and the managed SystemC SDK |
| `cpu/` | Architectural state, pure instruction preview, issue/commit, execution gates, CPU breakpoint/watchpoint checks | Its current domain/services interfaces; no RSP or socket dependency |
| Platform/session and runner | Sole kernel/composition, boot, ELF loading, host lifecycle, endpoint announcement and final report | Platform interfaces and the optional binding |

The reusable `debug/rsp/` subtree includes nothing from `cpu/`, `platform/`,
`ip/` or `adapters/`, and no SystemC/CCI header or library. Its namespace,
diagnostics, tests, build metadata and include names contain no product or
project names. OS-specific socket code remains a replaceable transport
mechanism. The subtree can be built independently of the virtual platform.

The CPU debug gate provides the stopped state and run controls. IP engines
own register behavior. The binding reads them through debug transport
without changing register state.

## 2. Abstract RISC-V target contract (`debug/rsp/`)

These source declarations illustrate the reusable boundary; they are not an
installed header or ABI. A target supplies stable hart IDs, ISA/register
metadata, memory regions and actual operation capabilities. The protocol
layer translates requests; it never interprets instructions or mutates CPU
state directly.

```cpp
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace riscv::debug {
using hart_id = std::uint64_t;
using bytes = std::vector<std::uint8_t>;
enum class error_kind { not_ready, busy, range, stale, terminal, capacity, capability, access };
struct error { error_kind kind; std::string detail; };
template<class T> using result = std::variant<T, error>;
struct accepted {};
struct token { std::uint64_t epoch, sequence, revision; };
enum class base_isa { i, e };
enum class reg_kind { gpr, pc, fpr, csr };
struct reg_desc {
    std::uint32_t number, architectural_index, bits;
    reg_kind kind;
    std::string name, feature;
    bool writable;
};
struct hart_desc {
    hart_id id;
    unsigned xlen, gpr_count;
    base_isa base;
    std::vector<std::string> extensions;
    std::vector<reg_desc> registers;
};
enum class region_kind { rom, ram };
struct region {
    std::uint64_t address, length;
    region_kind kind;
    bool readable, writable, software_patch;
};
struct capabilities {
    bool execute_points, software_points, read_watch, write_watch, access_watch;
    std::uint32_t max_points;
};
struct description {
    std::vector<hart_desc> harts;
    std::vector<region> memory;
    capabilities operations;
    std::vector<std::string> readonly_monitor_prefixes;
};
struct reg_value { std::uint32_t number; bytes value; };
enum class stop_kind {
    attach, interrupt, hardware_break, software_break, write_watch, read_watch,
    access_watch, step, target_halt, budget, exit, failure, disconnect
};
struct stop_record {
    token state;
    hart_id hart;
    stop_kind reason;
    std::uint8_t signal;
    bool terminal;
    std::optional<std::uint64_t> address, exit_value;
    std::string target_code;
};
enum class run_kind { continue_run, single_step };
struct run_action {
    hart_id hart;
    run_kind kind;
    std::optional<std::uint64_t> new_pc;
};
enum class point_kind { hardware_execute, software_execute, write, read, access };
struct point { point_kind kind; std::uint64_t address, length; };
class stop_sink {
public:
    virtual ~stop_sink() = default;
    virtual void stopped(const stop_record&) = 0;
};
class target {
public:
    virtual ~target() = default;
    virtual const description& describe() const = 0;
    virtual result<stop_record> inspect() const = 0;
    virtual result<std::vector<reg_value>> read_registers(token, hart_id,
        const std::vector<std::uint32_t>& numbers) const = 0;
    virtual result<token> write_registers(token, hart_id,
        const std::vector<reg_value>& values) = 0;
    virtual result<bytes> read_memory(token, hart_id, std::uint64_t address,
        std::size_t length) const = 0;
    virtual result<token> write_memory(token, hart_id, std::uint64_t address,
        const bytes&) = 0;
    virtual result<token> change_point(token, hart_id, point, bool insert) = 0;
    virtual result<accepted> resume(token, const std::vector<run_action>&) = 0;
    virtual void request_halt_all() noexcept = 0;
    virtual result<std::string> monitor(token, const std::vector<std::string>&) const = 0;
};
}
```

The binding receives a `stop_sink` when composed. Accepted resume arms an
operation; its eventual stop is delivered through `stopped`, including the
responsible hart. There is no immediate wire `OK` for continue/step. All target
methods and stop callbacks run on the target's owner executor except
`request_halt_all`, which only latches an all-stop request and is thread-safe.
The socket worker queues other commands to that executor; it never reads
architectural state. The protocol layer supplies no simulation scheduler.

Tokens cover the stopped target, not a copied register store. Epoch changes
on reset/image replacement, sequence on stop and revision on accepted edits.
Validate the whole token, hart, register set/range, widths, permissions and
phase before changing anything. Accepted register/memory edits invalidate
cached instruction previews. Failed/stale/unsupported requests have no effect.
Whole-register writes and multi-hart run actions are prevalidated as a unit;
there is no partially applied `G` or half-resumed all-stop target.
For immutable x0, a zero-valued write is an accepted no-op; a nonzero value
refuses the whole request. Other read-only registers may only be repeated
unchanged as idempotent values in a whole-register write; attempts to alter
them are refused. Do not make ordinary `G` fail merely because it includes x0.

### Descriptor and XML rules

XLEN is declared as 32 or 64, GPR count as 16 or 32, with base E or I
respectively. Registers carry explicit numbers, names, widths, architectural
indices and standard feature names. The descriptor declares F/D and the exact
optional CSR set; absent registers/CSRs are unavailable, not fabricated zeros.
D requires F; FP register width is 32 for F and 64 for D. FP control registers
and CSRs are each declared once, not duplicated between feature groups.

Generate `target.xml`, `g/G` ordering/length, `p/P` lookup and expedited PC
from that one declaration. Validate unique numbers/names, required x0/PC,
feature/width consistency, bounded register packet size and valid hart IDs.
Reject unsupported feature combinations instead of truncating a schema.
The first wire encoding is little endian; another byte order is explicitly
unsupported until qualified. Hart register schemas must be homogeneous within
one connection; heterogeneous harts require another design, not XML switching
behind GDB's register cache.

The first synthetic targets are deliberately different:

| Target declaration | GPRs | PC register number | `g/G` bytes |
| --- | --- | --- | --- |
| RV32I | x0..x31, 32-bit | 32 | 132 (33 wire registers) |
| RV32E | x0..x15, 32-bit | 32 | 68 (17 wire registers) |

“RV32E with 16” means 16 GPRs plus PC; no x16..x31 are advertised or padded
into the wire packet. Further F/D/CSR/XLEN cases use descriptor-sized values
and receive their own tests before support is claimed. The GNU
[RISC-V features](https://sourceware.org/gdb/current/onlinedocs/gdb.html/RISC_002dV-Features.html)
and [target-description format](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Target-Description-Format.html)
guide generation; qualification uses the installed GDB 15.1 rather than
assuming every current-manual feature is accepted by that client.

Memory-map XML is also generated from declared nonoverlapping regions.
Advertise `qXfer:memory-map:read+`; read-only executable memory is `rom`,
so ordinary GDB `break` can select execute breakpoints when patching is
unavailable. With a target map, GDB 15.1 defaults to
`mem inaccessible-by-default on`: addresses outside its declared ranges
are inaccessible and GDB can refuse a read without sending an `m` packet.
Generate entries for IMEM, DMEM and every constructed canonical peripheral
window, including windows containing write-only registers. Peripheral windows
use `ram` because the XML map has no I/O region type; this does not grant
debug write permission or make every register readable. Region flags are
coarse bounds/capabilities, not proof of per-register permissions. Each
target operation still admits the exact range/phase. Actual gaps stay absent
and the target refuses invalid reads even if the user changes GDB's policy.
See the [memory-map format](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Memory-Map-Format.html)
and [memory access checking](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Memory-Region-Attributes.html#Memory-Access-Checking).

## 3. Kalam binding and CPU interface (`debug/kalam/`)

Only this binding knows `kalam::cpu`, SystemC/CCI, TLM, control frames and
the platform report. It translates the generic contract to the CPU debug
interface in `cpu/` and the real debug memory route. It owns time/determinism policy;
those rules must not leak into `debug/rsp/`.

The binding supports one RV32I hart at UT or LT with quantum 1 and all
components at the same rung. Refuse CX/RTL, other quanta, mixed/unqualified scheduling or missing
components; never silently change a quantum or substitute an ISS for RTL.
The descriptor supplies 32 GPRs and PC, all 32-bit, with no FP or CSR feature.
The binding exposes the complete canonical IMEM/DMEM/peripheral-window map
specified above, with IMEM read-only to an ordinary stopped debugger. Exact
register debug permissions still come from the existing access map; a `ram`
window does not override a write-only register's unreadable debug value.
Existing boot loading is a separate phase.

The CPU debug interface in `cpu/` exposes
the following concrete operations; fixed RV32I values here belong solely to
this binding, not the reusable target interface:

| Operation | Contract |
| --- | --- |
| `inspect()` | Copy the current fully settled stop snapshot: token, x0..x31/PC, cycle/retirement counts, settled edge/ticks, stop cause, architectural halt/cause, optional watched address/EXIT, terminal flag |
| `write_registers(token, values)` | Validate all 33 values, x0=0 and PC alignment; atomically edit and invalidate existing ISS issue generations and previews; return the fresh token/snapshot |
| `insert_point/remove_point(token, kind, address, length)` | Idempotent insert/remove; aligned length-4 execute point, or nonzero nonwrapping data interval; 64 points total; no partial change on refusal |
| `resume(token, mode, optional_pc)` | Validate phase/token/PC together, consume the stop once and arm the run mode; do not notify a kernel event from this method |
| `request_halt_all()` | Only set a lifetime-stable atomic latch; the CPU checks it at the common execution gate |
| `at_gate()` | Host-only arrival/terminal state and logical cycle after `sc_start` returns; not an unsynchronized network read |
| `prepare_gate()` | Called only after all current-time activity is drained; form/reuse the pure instruction preview, select a stop or ready state and return its immutable record |
| `release_gate()` | Validate a ready/armed gate, mark release pending and notify the private CPU release event with `SC_ZERO_TIME` exactly once |

The CPU snapshot uses its existing `halt_reason`; the binding maps that to
the generic stop reason plus a target diagnostic string. No generic header
includes that enum. Running/uninitialized state is an error, never zero-filled
registers. Register edits create no retirement or IP event and never clear
hardware reset/hold or strict architectural halt.

Register writes and single step are refused during strict architectural halt.
Continue without a new PC may run the original remaining halted clocks/control
script, without fetching or clearing the cause. Only a real scheduled reset
may release it. Report the halt transition once, not once per idle clock.
All mutation/resume is refused after terminal completion; edits/new-PC requests
are also refused during reset/hold. A debug pause is distinct from the core's
`halted` bit and from `run_result.done`.

### 3.1 Common gate: how the kernel returns and resumes

**The gate is unconditional at every logical cycle in this binding,
including debugger-disabled and attached-but-uninterrupted runs.** Inserting
an extra event wait only when a debugger happens to stop is prohibited.
This applies only to the UT/LT quantum-1 composition served by this binding;
debugger-disabled LT runs with other quanta and CX/RTL keep their existing
execution paths and are not forced through this per-cycle gate.

After the preceding cycle has settled, the existing CPU thread reaches its
pre-issue gate, records arrival/cycle, calls `sc_pause()`, then executes
`wait(private_release_event)`. It has not published current-cycle retirement
or performed data transport. It remains that same suspended thread; do not
finish it, spawn a replacement, reset or reload on resume. `sc_stop()` remains
terminal and is never used for a resumable stop.

The session's owner-thread driver uses this sequence on every gate:

1. `sc_start()` returns because the CPU requested pause. Verify `at_gate()`;
   an unexpected pause, starvation or terminal return is handled explicitly.
2. While `sc_pending_activity_at_current_time()` is true, call
   `sc_start(SC_ZERO_TIME)` to drain runnable processes, updates and delta
   notifications **without advancing time**. Bound the iterations and fail
   on delta livelock. Do not release the CPU during this drain.
3. Settle the domain/all participant callbacks through the already committed
   boundary, drain any resulting current-time notifications by the same loop,
   then recheck that no current-time activity or unsettled participant remains.
4. Call `prepare_gate()`. The CPU forms its pure preview and decides whether
   it must stop. Only now can the binding publish a stopped record to the host
   and generic `stop_sink`; the kernel is quiescent and the CPU is parked.
5. If stopped, service owner-executor requests while making no `sc_start`
   call or event notification. If ready, or after a valid resume arms it,
   call `release_gate()` once and re-enter `sc_start()`. This is the same
   private release event and phase used by the uninterrupted run.

The socket thread cannot call the driver. The stop callback is emitted once
per stop sequence only after step 4, so the session never treats an internal
gate pause as an observable debugger stop. While waiting for a client, all
kernel clocks/devices, logical steps and remaining budgets are frozen.
Host wall-clock delay cannot become a simulated pin event.

**Ordering invariant:** immediately before every release, the CPU is the sole
process made runnable by that private event and no peer is runnable or queued
at the current time. All peers from the preceding edge have finished before
the CPU admits another instruction. CPU-created notifications then proceed
through the ordinary scheduler. Stopping inserts only host time between
quiescence and that same release; it inserts no extra modeled wait, release,
notification or current-time peer interleaving.

This specifies a common phase order, not preservation of an accidental old
runnable-queue order. At LT an admission in cycle c may stage effects only for
closing edge c+1. Edge-c observers use the already published c-1 history; they
cannot observe current speculative core state as a settled result. UT admits
one logical step after its preceding callbacks settle. Components depending
on another out-of-phase observation are outside this first binding until
they are reconciled. The CPU implementation must still pass the existing
settled-edge/firmware regression traces with debugging disabled. A toy
quiescence probe alone does not prove the integrated platform unchanged.

### 3.2 Pre-access watchpoint preview and exactly-once admission

At the quiescent gate, check pending terminal/architectural observations,
interrupt/attach requests and execute points first. For an executable cycle,
use the existing pure IMEM fetch and `iss::prepare` to discover the memory
operation, original architectural byte address, width and enabled lanes.
This occurs **before retirement publication, data transport or commit**.

Keep one CPU-owned preview keyed by boot/image epoch, architectural revision,
logical cycle, controls and PC. It contains the instruction/issue and any
pending watch match. A preview performs no data access, retirement or CPU
fetch trace/statistic publication. On actual admission, count/trace that
instruction fetch once, publish its retirement intent and consume the cached
issue once through the existing data/resolve/commit/closing-edge sequence.
An instruction that later halts still has its one admitted fetch attempt.

On a watch stop the PC is the **watched instruction's PC**. Its store/read
has not happened, and its cycle/budget/retirement have not advanced. Resume
reuses the unchanged preview; it neither repeats a counted fetch nor issues
an access twice. Register/PC edits, accepted debug memory edits or reset/image
replacement discard the preview and invalidate any ISS issue generation.
A fresh pure preview is then required; the discarded preview was never
counted as an admitted fetch. Point removal/insertion alone does not edit
the architectural instruction. No abandoned preview can later commit.

Watchpoints match enabled bytes of the pending CPU data request, including
peripheral addresses; they exclude instruction fetches, debugger accesses
and settling peeks. For overlaps report the lowest matching accessed byte,
then access/write/read kind order. For GDB 15.1 RISC-V, report the pre-access
`watch`/`rwatch`/`awatch` stop for admitted points. GDB can then remove the point and single-step
that instruction itself. A peripheral read side effect occurs in that step,
not in the watch stop, and is never undone or replayed.

### 3.3 Client-visible value watches and unreadable registers

GDB's `watch`/Z2 is a value-change watch, not an unconditional write-access
notification. GDB reads the value and may show no hit when a store leaves it
unchanged. In GDB 15.1 a failed value read, including a memory-map refusal,
can also cause it to step the instruction and continue without presenting the
watch hit. A `T05watch` packet alone is not evidence of a user-visible stop.

The binding therefore refuses Z2 insertion with E03 unless the entire watched
range has a side-effect-free, available debug value at the admitted boundary.
Use the existing access metadata and pure debug-read route; do not call normal
transport, consume a latch, or invent a value to admit it. Validate the exact
register range, not just its enclosing memory-map window. A failed insertion
leaves points, model state and execution unchanged. If a previously admitted
value becomes unavailable at a later hit, report a typed debug-access failure
before the data access rather than emitting a misleading watch stop or
automatically continuing. The normal failure path preserves its diagnostic.

Z3/rwatch and Z4/awatch require real CPU access observation but do not require
a readable value: they can identify an access to a write-only or otherwise
unreadable location and GDB may display `Value = <unreadable>`. They retain
the pre-access packet semantics above; GDB's automatic step may already have
performed the access when the user sees the hit. No new read permission is
created. For a write-only GPIO alias such as OUT_SET, use awatch to observe
the bus access; do not fabricate an OUT_SET debug value. A plain watch on it
is explicitly refused. These distinctions follow GDB's
[watchpoint commands](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Set-Watchpoints.html).

For a direct continue/step with a still-installed hit point, suppress only
that stop's matching execute/watch points for the one pending execution
attempt. Tie the bypass to the stop token, preview key and hit point set;
discard it on architectural/memory edit, reset or PC change. Newly inserted
points are not silently bypassed. With GDB's ordinary remove/step/reinsert
sequence the removed point needs no bypass; do not add a second hidden step.

Stop precedence has two phases. At a gate, previously committed failure,
EXIT, architectural-halt transition and completed single step precede
interrupt/disconnect/attach, then execute points, then the pending-access
watchpoint. Once released, the instruction completes its ordinary sequence;
failure/EXIT/architectural halt outrank a step-completion stop at the next
settled gate. A raw access-watch packet for an EXIT store is emitted **before**
the write, but that does not promise a user-visible pre-EXIT watch stop:
EXIT is write-only, so plain watch/Z2 is refused, and GDB's automatic step
after an awatch hit can commit EXIT and terminate before showing the watch.
For a reliable user pause before EXIT, approach its store with an instruction
breakpoint (`hbreak`, or plain `break` through the IMEM rom map). If already
stopped at that instruction, the current stop is the pre-store pause; a
continue can step over a breakpoint at the current PC. Subsequent explicit
resume/step commits EXIT once, terminally settles every participant and
reports the real outcome. Do not hide an initial access-watch packet merely
because its pending instruction might write EXIT.

Single step stops after one retirement or an earlier real halt/failure/EXIT/
budget boundary. It does not create another budget or conceal reset/hold
cycles. The CPU core's strict ECALL/EBREAK/illegal/misalignment rules remain
authoritative; a debugger execute point is not a forced architectural halt.

## 4. Debug memory and software breakpoint capabilities

The binding routes IMEM inspection explicitly to IMEM and other admitted
addresses through the actual decoder/debug sockets. LSU access to IMEM
remains unmapped. Validate full nonwrapping ranges/capabilities before any
transfer; use legal aligned 1/2/4-byte debug chunks for reads. Short/unknown/
WO/unmapped reads fail the whole request without partial or invented data.
Write-only GPIO and simctl registers remain unreadable by debug transport;
their ordinary architectural read-zero behavior is not a debug-read fallback.
Settle engines before debug reads: their existing `advance_to(c)` must be
an idempotent no-op at the exposed boundary, not new model progress.
No time, IP statistics, latches, PUTC/EXIT or watchpoint changes are allowed.

Current `transport_dbg` writes are a boot backdoor, not general stopped
memory writes; peripheral writes are refused. Deny unsupported requests
before invoking a target so a denied debugger request cannot poison its
fault sink. An existing backdoor write is at most one legal aligned 1/2/4-
byte transaction in its actual admitted window. Larger requests require a
separate atomic writer capability; no prefix of a denied write is applied.
Do not assert hold/reset, call normal transport or cast away const to bypass
this restriction. ELF loading remains the runner's normal boot operation.

General stopped `M/X` needs an atomic memory edit capability.
`Z0` needs a 4-byte EBREAK patch lease: save/install/compare-restore
the owned bytes and invalidate the lease on image replacement. Register it
as a software point so the CPU stops before the synthetic trap reaches its
strict ISS. Unowned EBREAK instructions retain their architectural meaning.
From a software-point stop, restore the original instruction for one execution
attempt and reinstall before another instruction is admitted. If GDB has
already removed/stepped/reinserted it, do not perform another step. A direct
client's internal step must expose an intervening watchpoint, interrupt,
terminal halt/EXIT or failure, not swallow it. Cleanup mismatch retains a
failed stop rather than overwriting a new image.

These write/patch capabilities are absent today. Until provided, refuse
unsupported `M/X`, return an empty unsupported `Z0/z0` reply, omit `swbreak+`,
and advertise the descriptor's IMEM `rom` map so plain `break` can use `Z1`.
Actual `Z1` execute points and `Z2/Z3/Z4` watchpoints do not require patching.
Synthetic targets with write and patch support exercise these
packets. The Kalam-SoC binding supports hardware execute points and data
watchpoints.

## 5. RSP and connection contract

The GNU [remote protocol](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Remote-Protocol.html),
[packet definitions](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Packets.html),
[queries](https://sourceware.org/gdb/current/onlinedocs/gdb.html/General-Query-Packets.html),
[framing](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Overview.html),
[acknowledgments](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Packet-Acknowledgment.html),
[stops](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Stop-Reply-Packets.html)
and [interrupts](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Interrupts.html)
are protocol authorities. Initial operation is all-stop, one process, with
target-declared harts. Do not advertise multiprocess/non-stop extensions.

| Packets | Behavior |
| --- | --- |
| `?` | Current settled stop/terminal record; no execution |
| `g/G`, `p/P` | Descriptor-ordered register access, including PC and declared optional CSRs; full validation before writes |
| `m/M/X` | Capability-checked memory read/hex write/binary write |
| `c[addr]`, `s[addr]`, `vCont` | One validated run request; `vCont?` reports only implemented c/s actions; selected hart/all-stop rules are explicit |
| `Z0..Z4`, `z0..z4` | Idempotent paired point operations; actual target capability controls success |
| `qSupported`, `QStartNoAckMode` | Negotiated implemented features and acknowledgment state |
| `qXfer:features:read`, `qXfer:memory-map:read` | Bounded XML chunks generated from the declared register/memory schemas |
| `qfThreadInfo`, `qsThreadInfo`, `qC`, `H`, `T` | Enumerate/select declared harts as nonzero stable thread IDs; reject unknown/ambiguous IDs |
| `qRcmd` | Bounded tokens matched to target-declared read-only monitor prefixes; no arbitrary interpreter |
| `D` | Restore/remove owned points safely, acknowledge, then continue under the original budget; cleanup error retains the stop |
| `k` | Kill with a non-success target outcome, no fabricated firmware EXIT/PASS; no legacy k reply |

The reusable codec derives PC register number, byte width and thread ID in
stop replies from the description/stop record. Trap events use the GDB trap
signal; watch stops carry the pending access address. Interrupt, target-halt
and failure signal codes come from the binding's GDB-signal mapping,
not a host OS signal number or a parsed product-specific diagnostic string.
The generic codec encodes the supplied signal field without knowing the CPU.
Interrupt, target
halt, budget and failure remain distinct outcomes. Only an actual EXIT can
produce a firmware exit reply; preserve its full value in the binding report
even if the wire uses its low eight bits. Only full EXIT zero supports PASS.

Initial wire packet-data limit is hex `1000` (4096 bytes), including escapes.
Check checksum over transmitted bytes before decoding binary escapes. A raw
`0x03` **inside** a frame is data, including in X; an out-of-frame `0x03`
is Ctrl-C. Do not require/expect `0x03` to be escaped. Bound partial frames,
requests and transmit storage. Oversize, truncated, overflow, invalid-hex
and bad-checksum input cannot reach a target mutator. Response compression
is not generated in the first increment.

Start each connection in ack mode. Negative acknowledgment retransmits the
cached encoded reply without redoing a mutation. No-ack starts only after
explicit successful negotiation. Duplicate point operations and identical
state writes are idempotent; a second run packet cannot resume twice. RSP
has no universal request ID, so never replay mutations after TCP reconnect.
Unknown optional packets get an empty reply; malformed supported requests
get numeric errors, not silent acceptance. Zero-length write probes mutate
nothing. No signal injection, conditional points, flash/host file I/O,
reverse execution, snapshots, replay or restart is advertised.

Initial common features are `PacketSize=1000;QStartNoAckMode+;qXfer:features:read+;qXfer:memory-map:read+`.
Advertise breakpoint stop-reason features only when supported/tested.
Stable numeric errors are malformed E01, range/register E02, capability/phase
E03, stale E04, busy E05, capacity E06, terminal E07 and access E08. Preserve
target diagnostics in the binding report; never substitute OK or partial data.

The generic monitor parser performs only bounded hex decoding and token/
prefix validation on complete whitespace-delimited tokens; a byte-prefix
match such as `state-extra` is not the command `state`. A binding supplies
its read-only query schema, argument validation and output;
there is no shell, expression evaluator, file access or mutating callback.
The Kalam binding declares `state`, `cycle`, `rung`, `cci list` and
`cci get <full-name>` over the existing broker/snapshot. No CCI implementation
or fixed command set is compiled into the protocol layer.

The first transport listens on IPv4 `127.0.0.1`, one client. The binding's
locked, pre-elaboration CCI options are `soc.debug0.enabled` (bool, false),
`soc.debug0.port` (unsigned 0..65535, 0 for OS assignment) and
`soc.debug0.wait_for_client` (bool, true). The optional provider owns that
configuration object. Missing providers/unknown presets are refused. Report
the actual endpoint; a fixed-port collision fails without fallback. Generic
transport configuration contains only an address/port, not these CCI names.

Wait-for-client attaches at a real initialized boot boundary, before the
first executable instruction. Earlier connections wait in the listener
backlog. Once the stop is ready for negotiation, the driver
(`debug/kalam/gdb_driver.cpp`) passes the bound endpoint once to a ready
callback its owner supplies, and writes nothing about it itself.
`kalam-vp-sim` writes it to the file named by `--endpoint`, one line
`127.0.0.1:<port>`, first to a new staging file of its own beside it and
then renamed to `FILE`; a file it cannot write refuses the run, and only
that staging file is removed. The runner (`vp/kalam_vp.py`) waits for
that file, reads it whole as a regular file and announces
`GDB_ENDPOINT 127.0.0.1:<port>`. Where it shows the simulator's own
messages or result, it writes that token `GDB-ENDPOINT`.
The runner currently requires wait-for-client.
Loss during execution latches a stop. Loss while parked keeps the held
stop, as does an interrupt byte received while parked. Clean owned
patches and points before admitting a replacement client. Failed
restoration retains the parked stop and blocks replacement.
Reattach resets negotiation/caches, takes a fresh token and does not resume
automatically. Explicit detach must not trigger the lost-client halt path.

## 6. Integration boundaries and other backends

1. The CPU provides the common gate in section 3, including preview
   invalidation, pre-access watchpoints and the atomic interrupt latch.
   The generic server only uses the abstract target interface.
2. The platform session supplies the optional binding, gate driver, debug
   memory capabilities, report sink and owner-thread executor. The same
   gate phase applies to debugger-disabled baseline runs. The session
   retains a single CPU, a single SystemC kernel and one final report.
3. Stopped edits and patch leases require memory capabilities separate from
   boot loading.
4. A runner must use the existing CCI broker and ELF boot path and report
   the actual debugger endpoint. It owns debugger startup and connection
   lifecycle around the platform session.

A second binding, for example a Verilated RISC-V core without a RISC-V debug
module, must supply the same target description and stop/register/memory/
point contract. Its owner needs a proven halt/step gate, architectural GPR/PC
visibility and safe edit mechanism, instruction/access observation and an
honest memory capability map. Those may be simulation instrumentation around
the core; no physical debug module or missing RTL pin is assumed. Without
those facilities the binding reports unsupported, not fabricated support.
Each binding defines its own clock, reset and retirement behavior and
verifies that debugger stops preserve execution. It can use any RISC-V
implementation that provides the target interface.

## 7. Verification plan

**A — reusable protocol alone.** Use synthetic targets to exercise the protocol.
Compile/link `debug/rsp/` with only standard headers/libraries and its own
transport adapter; record the full include/link closure. A build with the
CPU/platform/IP/adapter and SDK include paths removed must still succeed.
Fail an independence guard if a forbidden include/library/product identifier
is injected. Use the **same** protocol suite against RV32I (32 GPRs+PC) and
RV32E (16 GPRs+PC), and prove XML, g/G lengths, missing-register refusals,
hart selection, optional features and memory maps follow each declaration.
Never qualify the second target by only changing a display label.
Use distinct nonzero values in every writable GPR and a distinct PC, keeping
x0 zero. Assert x1/x8/x15, the `$ra`/`$sp` aliases and PC through GDB, x31
for RV32I, and x16 absent for RV32E. Exercise G/P writes and readback so a
register-order error cannot pass merely because all values were zero.

Use managed GDB 15.1 plus an independent byte client. Exercise all packet
groups, ack/no-ack, fragmented/coalesced frames, retransmission, binary data
containing raw 0x03 versus out-of-frame Ctrl-C, oversize/overflow and invalid
tokens/ranges/registers. Test refusals leave state unchanged. Plant faults in
checksum, bounds, schema sizing, no-ack, stale-token and exactly-once dispatch
guards; require a failing test for each.

For watchpoints, the client fixture has a watched store at PC 0 to address
0x100 followed by another side effect at PC 4 to 0x104. Require the initial
RSP watch stop at PC 0 with **neither** effect applied. Record GDB's actual
remove-point/single-step/reinsert sequence. At the user-visible hit PC must
be 4, the first store applied once and 0x104 untouched. Continue explicitly
before allowing the second instruction. Repeat with a peripheral-like read
side effect. Plant the old post-commit stop: it must
fail by exposing PC 8/the second side effect before user continuation.

Add both B3 cases: a target range omitted from the XML map, and a mapped
range whose pure debug read fails. For each, compare plain watch with awatch
using actual GDB transcripts and the next instruction's side effect. The
legacy permissive Z2 fixture must reproduce the hidden hit; the proposed
binding's Z2 refusal must prevent any instruction from executing. Correcting
the map must restore a readable value-change hit. Check that an unchanged
value produces no user-visible watch hit, while awatch reports the access.
For a write-only EXIT fixture, show Z2 refusal, awatch's automatic step to
terminal EXIT, and an instruction breakpoint that really pauses before the
store; do not label an internal packet as a user-visible pre-EXIT watch stop.

Test ordinary `break` through the read-only memory map and Z1, not only
`hbreak`. Under both `set breakpoint always-inserted off` and `on`, capture
GDB's remove/step/reinsert/continue traffic and require exactly one execution
of the breakpoint instruction. Test a direct byte client that leaves hit
points installed too; it must not trigger a repeated stop or double step.
Capable synthetic targets additionally test M/X and Z0 leases; denied real
capabilities never turn into success in these tests.

**B — CPU and test memory.** Use the CPU debug gate. At UT and LT quantum 1, check initialization, GPR/PC
edits, stale ISS issue/preview invalidation, strict halt behavior, remaining
budgets, point overlap and GDB's actual watchpoint PC/step behavior. Count
pure previews separately from admitted fetches; repeated inspection/removal
and resume must yield one admitted fetch and one access/retirement. Editing
state at a watch stop must discard the old preview, never commit it later.

Compare uninterrupted, attached-uninterrupted and stopped/resumed runs using
the **same canonical gate driver**, at every boundary with varied host delay.
Match registers, retirement/bus/PUTC/EXIT traces, IP statistics, cycles and
settled time. Include same-time autonomous peers and multi-delta notifications,
and assert quiescence before each release. At the compared stops actually
perform inspect, GPR/memory reads, read-only monitor `cci get`, and insertion/
removal of points that are gone before resume. Assert those observations
leave model time, register/latch values, IP statistics and future execution
unchanged. Plant a debug read that advances an engine; the comparison must
catch it. Intentional register/memory edits use separate tests, not this
unchanged-execution equivalence claim. Plant a stop-only extra event wait
that reorders a peer, and a skipped-drain fault; the equivalence/phase checks
must reject both. Also run the debugger-disabled firmware and edge
regressions: matching the revised toy schedule alone cannot establish that
the real platform's existing behavior was preserved.
Measure the common gate's host cost on the same firmware/workload at UT and
LT quantum 1: original execution path versus the common-gate path, with
no interactive waiting and equal logical results. Record elapsed host time,
cycles/retirements, throughput, compiler/tool/machine identities and repeated
measurements. Do not extrapolate a bare empty-cycle probe to firmware or force
the gate onto other quanta/CX/RTL to obtain a comparison.

**C — session, unchanged firmware and front ends.** Requires the platform session, runner and ELF loading. Use `blink` and `counters`, real GPIO/counter watch
addresses, pure IMEM inspection, repeated side-effect-free reads, cleanup,
all real capability refusals and truthful final reports. Budget exhaustion,
debugger kill and strict CPU halt cannot become PASS.
Cover each constructed peripheral window in the map. On WO GPIO OUT_SET,
require plain-watch refusal and an awatch hit with exactly one real write
and no synthetic debug value. For EXIT require refusal of plain watch and a
user-visible instruction breakpoint before its store, followed by one actual
EXIT on explicit resume. Exercise awatch-to-EXIT termination separately, with
no claim that it provides a user-visible pre-store pause.

Qualify these client paths independently:

- Managed `riscv-none-elf-gdb` 15.1, scripted batch commands and packet logs.
- [Seer](https://github.com/epasveer/seer) as an MI front end over that managed
  GDB: configure the executable/remote target; prove attach, ordinary
  breakpoints, watchpoints, step/next/finish, registers, memory and disconnect.
  Do not claim the GUI works from a successful batch or MI transport alone.
- VS Code through managed `riscv-none-elf-gdb-py3 -i=dap`: prove DAP
  initialization, actual launch/attach, stops, variables and disconnect.
  A Python-enabled build alone is not DAP proof.
- TRACE32 later: verify its official connection documentation/licence and
  run it before a compatibility claim; a manual experiment is not assumed.

Use managed tools only. GDB `target sim` is not an independent ISA reference.
Retain frozen inputs or a committed reconstruction recipe, hashes, exact
commands, test inventory, client transcripts and planted-fault results. No
clean-host, Windows/WSL, laptop or universal-client claim follows from this
Linux-host evidence. No reverse execution, snapshots or replay is in scope.
