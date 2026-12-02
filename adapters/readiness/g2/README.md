# Shared-clock readiness probe

This fixture proves that one Verilated module and a cycle-based SystemC
stand-in can share the selected SystemC kernel and clock. It is not a Kalam
IP implementation, student block interface, CCI proof or full RTL platform.

The 8-bit counter fixture exercises 640 rising edges, enable/hold behavior,
initial and mid-run synchronous reset, and two wraparounds. The checker compares
RTL and stand-in outputs against each other and an independent expected value.
Two seeds must pass. A stand-in mismatch and a deliberately wrong expectation
must fail. Sampling occurs 1 ns after the rising edge, after signal settling.

Run using the managed Python, with explicit installed tool paths:

```sh
python3 -B adapters/readiness/g2/run.py --systemc-root /path/to/systemc/3.0.2/systemc --verilator /path/to/verilator/5.052/tool_bin/verilator --make /path/to/make/4.4.1/tool_bin/make --cxx /usr/bin/g++ --build-dir /tmp/kalam-g2-new-build
```

The build directory must be new and under `/tmp`; reruns use a new directory.
No tools are installed. The runner validates pins and checks `ldd` for exactly
one SystemC library resolved from the selected SDK. Commands, outputs, source
hashes and case results are saved in `evidence.json` in the build directory.
Build or run failures return nonzero and preserve that evidence. No CMake or
CCI is used. No broad host-support or timing-conformance claim follows.
