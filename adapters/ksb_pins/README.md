# KSB pins to SystemC IP

`kalam_ksb_pins` is a C++17 interface target. It connects a rising-edge RTL
initiator to one SystemC UT or LT target, using the shared SystemC 3.0.2 kernel.
The signal names and widths come from Spec v1.1 §5, with the clock, already
synchronised reset/hold and halt observation from §§2 and 10. The platform
owns synchronisers, global address decode and one-hot selection. This adapter
uses target-local byte addresses and creates no clock or register behavior.

The constructor receives the target view, authoritative control frame, sticky
fault sink, shared period and a **pure reader** of that same target. The target
and reader outlive the adapter. `register_reader(const regs::bank&)` supplies
the reader for GPIO and counter banks using their existing decode/peek
contract. It has no read receipt, mutation, statistic or TLM call. A later
memory/decoder composition must supply its own equivalent pure read surface;
debug transport is not substituted for normal peeking.

The platform clock has closing edges at `k * period`, starting at `period`.
Falling edges are exactly halfway between them. All RTL state changes on
rising edges; combinational fetch/decode/data paths settle in delta cycles.
Read data follows pure peeks throughout that settling. Invalid intermediate
addresses produce no real access, read receipt or sticky access failure.
The final request must be stable by the falling edge and through the closing
edge; a change after admission is a framework fault. No physical timing or
delayed-SV-source support follows from this phase contract.

- **LT target:** one real zero-delay TLM call at the falling edge admits the
  final access in cycle `c`. The target engine applies its store or read
  receipt at the existing closing edge `c+1`. The read returned by transport
  must agree with the pure word delivered to RTL.
- **UT target:** the pure word is available before the edge. Because UT
  commits inside `b_transport`, the single real call is deferred to the
  closing edge itself. Reset/hold use the UT view's logical-step controls;
  hold release is admitted before the first released access. UT still has
  no cycle accuracy: GPIO input latency is hidden and CYCLE counts retired
  instructions. The target continues to report its actual UT rung.

Every target call must return without waiting or annotating delay. A positive
TLM response and a filled, successful typed `access_status` are both required.
Failure is sticky even if SystemC report actions are ignored; later accesses
are suppressed. Already admitted effects cannot be rolled back after a
framework failure, so such a run cannot report success.

This version accepts **word-aligned KSB addresses**. It issues four-byte
payloads; read words use all lanes, and writes forward the four KSB byte
enables and pre-positioned write-data lanes. Peripheral partial writes are
refused by the real target under MAP-03. A non-word-aligned pin address is
explicitly refused; it is never silently rounded or assigned invented LSU
semantics. Architectural subword-load extraction/validation and the exact
LSU lane/address mapping remain with the supplied core interface. There is
no read-width pin in KSB §5 and none is invented here.

KSB-04 is checked on each admitted cycle: read and write cannot both be set,
and reset, hold or halt suppress all accesses. The pins must agree with the
published control frame. The target IP enforces its own access and reset rules.
KSB-05's global slave selection remains a platform/decoder responsibility.

No new CCI parameter is introduced. `target_rung()`, access/peek counts and
the first failure code are available to the platform report. The test fixture connects a Verilated initiator to GPIO and counters at UT
and LT, including an intermediate LO peek followed by a final HI read. The
fixture covers the pin bridge in isolation.

The proof runner builds only under a new scratch directory, checks the
exact test inventory and both consumer header closures, records all commands
and hashes, and isolates mutations from the source tree:

```sh
$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3 -B tests/rtl/pins/run_checks.py --build-dir /tmp/kalam-rtl-pin-checks --mutations
```
