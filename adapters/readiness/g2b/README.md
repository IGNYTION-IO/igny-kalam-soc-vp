# Combinational return-path readiness probe

This qualifies a boundary needed by the Spec v1.2 VP architecture. It does
not establish Spec v1.2 hardware conformance.

A private Verilated initiator drives an address into a SystemC bridge, which
performs a zero-delay TLM read and returns data to the RTL. The RTL captures
the result on the closing edge of that request cycle. This is a tool-boundary
fixture, not a Kalam-SoC IP, student port contract or complete bus adapter.

The target implements `data = address XOR 0xa55a39c3` byte by byte. The checker
derives address and expected data independently from its own request history.
Every consecutive active request has different data, including address wrap;
stale responses cannot pass by coincidentally returning equal values.

Four positive cases cover normal/reversed construction order and address
bases 0 and 0xffffff00. The latter must observe two 32-bit wraps, one in each
reset epoch. Five negatives cover a stale response, skipped update, constant return,
unbound return and wrong expectation. The unbound case must fail during
elaboration with SystemC E109. Functional negatives must fail a captured value.
Sampling the captured flop after delta settling cannot repair an incorrect
value captured at the edge. No nanosecond wait, extra bus cycle or hand-called
Verilator evaluation makes the return path converge.

Run with managed Python and explicit installed paths:

```sh
python3 -B adapters/readiness/g2b/run.py --systemc-root /path/to/Crucible/tools/systemc/3.0.2/systemc --verilator /path/to/Crucible/tools/verilator/5.052/tool_bin/verilator --make /path/to/Crucible/tools/make/4.4.1/tool_bin/make --cxx /usr/bin/g++ --build-dir /tmp/kalam-g2b-new-build
```

The build directory must be new and under `/tmp`. Selected tools/SDK must
come from the installed Crucible tools tree; the system C++ compiler is a
prerequisite. Versions and runtime kernel path are checked. Compiler and
Verilator warnings fail the runner. No CMake, CCI or tool install is used.
Source/tool/kernel hashes, commands and per-capture traces are saved in
`evidence.json`. Argument refusals occur before build creation and return 2;
build/run failures return 1 with evidence when a build directory was created.

This proves only this fixture's zero-delay combinational mechanism on the
named host. Actual adapter read-side effects, IP edge/reset ordering, ISA
execution and student RTL compatibility require their own tests.
