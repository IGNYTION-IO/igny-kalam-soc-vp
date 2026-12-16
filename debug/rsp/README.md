# Reusable RISC-V remote protocol

This subtree implements the all-stop GDB Remote Serial Protocol over a
transport-independent RISC-V target. It contains no CPU implementation,
simulation scheduler, image loader or application runner. Spec v1.2.1 is the
current authority for the surrounding integration; this library implements
the generic boundary of the design contract.

`target.hpp` is the abstract backend contract. `schema` validates and owns
an immutable description, then generates target XML and memory maps from it.
`frame_decoder` handles bounded, incremental framing. `session` translates
requests and stop callbacks on the target's owner executor. `tcp_transport`
is a separate Linux IPv4 loopback byte adapter and has no reference to a
debug target. The core and adapter compile separately with C++17 and the
standard library; the adapter additionally uses the OS socket API.

The required source copyright banner is retained unchanged when extracting
the subtree. It is the sole exception to the independence guard's product
identifier rule. Names, diagnostics, build targets and dependencies below
that banner remain generic.

## Build

Configure this directory directly with CMake 3.24 or newer, then build
`riscv_rsp` and, on Linux, `riscv_rsp_tcp`. No external package lookup or
simulation include/link path is used. The integrating repository owns its
top-level build hook; that hook is not part of this subtree.

## Ownership and connection lifecycle

Construct the backend first and provide it with the session as its
`stop_sink`. The owner calls `feed`, `stopped`, `take_output` and
`connection_lost` serially. A socket worker queues received byte batches to
that executor and sends returned bytes; it never calls architectural target
operations. The test application instead polls the byte adapter from its
single owner thread. Neither mode supplies or advances a simulation clock.

The backend's `request_halt_all` is the only cross-executor target method;
it latches a halt and must outlive an outstanding interrupt/disconnect.
Continue and step have no immediate OK. The backend accepts an operation,
then eventually sends exactly one settled stop callback with a new token.
Backend validation is atomic and checks the complete epoch/sequence/revision
token. The session preserves that token until an accepted edit, a stop
callback, or an explicit `?` refresh. It does not refresh stale writes into
success.

Register access selects `Hg`'s hart; `Hg0` chooses the stopped hart and
`Hg-1` is refused as ambiguous. `Hc-1` continues all harts, while a plain
single step selects one current execution hart. `vCont` supports explicit
c/s actions and a default action, including `:-1` for remaining harts.
Unknown or duplicate explicit selectors are refused before resume. The
target receives the complete action list atomically. Point operations are
passed with the selected general hart; a backend declares and enforces the
meaning of that hart's point scope.

The session tracks points owned by the connection. Detach removes them
through the backend, then resumes the existing target budget and emits OK.
A restore failure retains the stop. Kill invokes the mandatory lifecycle
callback with `killed`, latches a halt and emits no legacy k reply. The
composition must record kill as a non-success outcome. It must not convert
it to a firmware EXIT.

Call `connection_lost` on EOF or I/O failure, including exceptions while
moving bounded output. It latches a halt and cleans owned points once the
backend reaches a settled stop. Keep that session/backend alive until
`cleanup_complete`; failed cleanup prevents replacement. A fresh session
resets acknowledgment mode and caches, takes a fresh stop, and does not
resume automatically. Explicit detach has its own close reason and must
not be followed by a lost-client halt.

## Capabilities and diagnostics

The descriptor supports homogeneous 32/64-bit harts, I/E GPR layouts, declared
F/D registers and explicit optional CSRs. Missing registers are unavailable;
RV32E has x0..x15 plus PC at register number 32, with no padding for x16..x31.
The first wire encoding is little endian. Other feature combinations and
heterogeneous schemas are rejected. Unit tests exercise 64-bit, F/D and CSR
wire widths; the real GDB qualification here covers RV32I and RV32E.
The C extension is refused until 2-byte breakpoint kinds are supported and
qualified. Execute points are 4 bytes long and require a 4-byte-aligned address.

Memory regions constrain requests but do not override exact backend access
checks. ROM produces XML `rom`; other windows use XML `ram`, including
peripherals with unreadable values. Whole M/X edits require a backend atomic
writer. Z0 requires a declared patch region and backend patch lease; absent
capability returns the unsupported empty reply. The synthetic target provides
those capabilities solely for protocol tests. No real memory write/patch or
CPU binding is supplied here.

`monitor rsp last-refusal` is a generic, read-only session diagnostic. It
shows the last numeric refusal and backend reason, also available to the
composition through `last_refusal()`. Other monitor queries must match
complete tokens in a target-declared read-only prefix and pass that target's
argument checks. There is no shell, expression interpreter or file access.

GDB 15.1 can describe a refused plain `watch` as "too many hardware
breakpoints/watchpoints". For an unreadable value, inspect
`monitor rsp last-refusal` and use `awatch` when access observation is wanted.
An access watch can display `<unreadable>` without granting debug read
permission. Before a write-only EXIT store, use an instruction breakpoint
while approaching the store; GDB's automatic watchpoint step can execute
EXIT before showing a user-visible watch stop.

## Bounds and protocol limits

The packet-data limit is 4096 transmitted bytes, including escapes. Checksum
validation precedes binary unescaping. Raw Ctrl-C inside a frame is data;
outside a frame it requests a halt. An input batch is limited to 65536 bytes,
reply queues to eight frames, monitor commands to 512 bytes and monitor
output to 4096 bytes. Capacity exceptions require the composition to close
the connection and take the lost-client path. Partial frames consume bounded
storage; connection timeout policy belongs to the composition.

Connections begin in acknowledgment mode. NACK and a request repeated before
its response acknowledgment retransmit the cached response without a second
target mutation. No-ack starts after successful explicit negotiation. An
identical pending run is not rearmed. RSP has no universal request ID:
post-ack identical state writes and point operations rely on the target's
idempotence, and reconnect never replays a mutation.

Unknown optional packets receive an empty reply. Numeric errors distinguish
malformed input (E01), range/register (E02), capability/phase (E03), stale
token (E04), busy (E05), capacity (E06), terminal (E07) and access (E08).
Only an actual firmware EXIT emits W; other terminal outcomes emit X with
the target-supplied GDB signal. The wire truncates an EXIT value to eight
bits; the composition must preserve its full value before deciding success.

No non-stop/multiprocess mode, signal injection, flash, host I/O, restart,
reverse execution, snapshot/replay, conditional points or response compression
is advertised. Linux loopback is qualified; other hosts and GUI clients are
not qualified by these tests.

Protocol authorities are GNU's [packet definitions](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Packets.html),
[framing](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Overview.html),
[acknowledgment negotiation](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Packet-Acknowledgment.html)
and [stop replies](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Stop-Reply-Packets.html).
