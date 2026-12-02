# SystemC RTL module wrappers

`cmake/KalamVerilator.cmake` uses Verilator 5.052, Make 4.4.1, CMake 4.4.5
and the SystemC 3.0.2 / CCI 1.0.2 SDK from the managed installation. The system
C++ compiler is required. Python is the managed 3.12.10
interpreter selected by `KALAM_PYTHON`. No tool download or host fallback is used.

Call `kalam_add_rtl_wrapper(target description.json)` from a producer's CMake
file. It generates a header, source and provenance manifest in the build tree,
then compiles each available view with Verilator's native `--sc` backend. The
wrapper exposes the declared SystemC ports and binds the selected native child
directly to them. Its clock input belongs to the platform; it creates no clock,
does not call `eval()`, and adds no sampling process or delay. Reset ports are
passed through with the semantics of their source module.

The only CCI parameter introduced here is **`<instance>.view`**, a string with
range **`model | student`**, default **`model`**. It is consumed during hierarchy
construction and locked immediately, because changing it would require a
different native child. Unknown views, selecting a view whose sources were
absent at build time, and unconsumed parameters beneath the wrapper's hierarchy
are refused before simulation. Set broker presets before instancing the module.
A missing view is recorded as unavailable; it never falls back to another view.
Source availability changes require a reconfigure/rebuild.

The port-description schema is demonstrated by `tests/rtl/probe.json`. It
requires an explicit provenance statement, one clock input, an exact port list,
and model/student source lists with their top module names. Source paths are
relative to the description file. Verilator's JSON frontend checks the actual
ports of every available view against the description. The manifest records
source and description hashes. Current support is deliberately limited to
unsigned, unpacked-scalar `logic`/`bit` ports, with packed widths 1..64 and input
or output direction. Unsupported types, arrays, directions and unknown schema
fields are refused. There are no SV parameter overrides in this version.

Both native views are compiled, but only the selected one is instanced. This
selects independently wrapped **SystemC module boundaries**. Sub-block selection
inside a single Verilated structural core requires the supplied block interfaces
and a structural SV generator; this wrapper does not implement that composition.
The wrapper probe has no Kalam block ports and makes no Spec v1.1 conformance,
KSB, ISA, shadow-mode, or lockstep claim.

The build audits actual compiler dependencies for the managed SystemC/CCI and
Verilator headers. Instancing the wrapper invokes the existing runtime SDK
guard, including rejection of same-version libraries loaded from another path.
Compiler warnings in handwritten and wrapper code are errors; installed
Verilator support headers are system includes. SV lint uses `-Wall` with fatal
warnings. The upstream CMake package's automatic host compiler cache is disabled.

From the repository root, using a new scratch directory:

```sh
$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3 -B tests/rtl/run_checks.py --build-dir /tmp/kalam-rtl-wrapper-checks --mutations
```

The runner saves commands, outputs, source/tool/kernel hashes and fault results
in `evidence.json`. The timed probe uses two instances on one 40 ns clock,
independent expected values, initial and mid-run synchronous reset, enable holds,
8-bit arithmetic wrap, and a 64-bit combinational output. Outputs must settle in
delta cycles at the closing edge's timestamp; no wall-time delay is inserted.
Normal and reversed instance construction must give the same result.
