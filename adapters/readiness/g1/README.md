# CCI readiness probe — Spec v1.2 development baseline

This standalone CMake consumer proves that the installed CCI can supply broker
presets to a SystemC module using the SystemC kernel igny installs (the G1
readiness probe).
It is not an implementation of a Kalam IP, a chip run, timing equivalence or
student-platform qualification.

## Run

Run it with `igny run` (see [Getting started](../../../docs/GETTING_STARTED.md)). The build directory must be new and under
`/tmp`; the runner writes `evidence.json` there and leaves the artifacts for
inspection.

```sh
igny run adapters/readiness/g1/run.py --build-dir /tmp/kalam-g1
```

Defaults select these tools, as igny installs them:

- `~/Crucible/tools/cmake/4.4.5/tool_bin/cmake` (CMake 4.4.5).
- `~/Crucible/tools/make/4.4.1/tool_bin/make` (Make 4.4.1).
- `~/Crucible/tools/systemc/3.0.2/systemc` (SystemC 3.0.2 build 1, CCI 1.0.2).
- `/usr/bin/g++` (host compiler; tested with GCC 15.2.0).

The `--cmake`, `--make` and `--systemc-root` options must resolve to these
locations; alternate host tools are refused. `--cxx` selects the host compiler.
Only this Linux host is claimed. SystemC's host C++ runtime is allowed by the
installed SDK's documented policy; that is separate from its kernel/CCI pin.

The equivalent configure/build commands for a positive consumer are:

```sh
~/Crucible/tools/cmake/4.4.5/tool_bin/cmake -S adapters/readiness/g1 \
  -B /tmp/kalam-g1-manual -G 'Unix Makefiles' -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/Crucible/tools/systemc/3.0.2/systemc" \
  -DCMAKE_MAKE_PROGRAM="$HOME/Crucible/tools/make/4.4.1/tool_bin/make" \
  -DCMAKE_CXX_COMPILER=/usr/bin/g++ \
  -DKALAM_PYTHON="$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
~/Crucible/tools/cmake/4.4.5/tool_bin/cmake --build /tmp/kalam-g1-manual --verbose
/tmp/kalam-g1-manual/kalam_g1
```

Use `run.py` for the full gate evidence, including the negative controls. The
public-command regression test repeats it in isolated scratch:

```sh
igny run adapters/readiness/g1/test_g1.py -v
```

## What is measured

`main.cpp` registers an actual CCI broker and supplies integer and JSON-string
presets before constructing `probe`. The module declares `cci_param`s, checks
the presets at elaboration, waits one nanosecond in a real SystemC process,
and observes the parameter there. The run advances to two nanoseconds and
checks the actual timestamp. Successful values 7, 19 and 0 distinguish preset
consumption from the declaration default (3). These are test-module values,
not chip configuration/conformance claims.

The CMake project uses `find_package(SystemCCCI CONFIG REQUIRED)` and the
standard imported target `SystemC::cci`. `cmake/KalamSystemC.cmake` selects
both SDK package directories and checks exported include paths and imported
library locations. It refuses other SDK prefixes, package directories and
CMake binaries. No repository-wide build or CCI-owned build file is changed;
a later top-level composition can use the same selection helper and add the
IP subdirectories.

Version equality is insufficient: a second SystemC **3.0.2**, such as a
distribution package under `/usr/include` and `/usr/lib`, has the same version.
Before compilation, `audit_headers.py` replays
the generated compile command in compiler dependency mode. It retains its
actual defines, include order and language flags and checks the canonical
origins of every SystemC/CCI dependency, including the critical entry/version
headers. This catches an injected foreign include directory even when it bypasses
the exported CMake target's include property.

The executable separately inspects its loaded images through Linux
`dl_iterate_phdr`. Exactly one kernel and one CCI image must resolve to the
pinned SDK files. It prints `SC_VERSION`, the kernel's runtime version,
`CCI_VERSION` from the header, and the actual mapped paths. CCI has no runtime
version function used here: the mapped `libcci.so.1.0.2` identity is pinned and
hashed by the runner. An `ldd` check independently records loader resolution.

## Controls and results

| Case | Required result |
| --- | --- |
| Presets 7, 19, 0 | Exit 0, actual value, JSON label, time 2 ns, no unconsumed preset |
| `probe.typo` | Exit 3, named `UNCONSUMED_PRESET`, time 0; no scheduled consumer run |
| Host CMake selection | Exit 2 before invoking it |
| SDK prefix `/usr` | Configure refuses |
| Imported target include changed to a second copy of the SDK headers | Configure refuses |
| Imported target library changed to a second copy of the kernel | Configure refuses |
| A second copy of the SDK headers injected ahead of the SDK in compiler flags | Dependency audit refuses before compilation |
| A second copy of the kernel selected via runtime library search | Executable refuses even though its bytes/version match; `ldd` confirms the copy was selected |
| A second copy of the CCI library selected at runtime | Executable refuses even though its bytes/version match |

Negative fixtures are temporary CMake overrides, header and library copies,
and library search directories inside the chosen build directory, so no host
SystemC package is needed. The installed SDK and host files are never modified. Configure/build refusals must have the named
pin/audit reason; an unrelated compiler error does not count as a passing
negative control. A negative executable must not emit the positive marker.
The runner requires both host SystemC files on this test host; it reports a
failure if a required negative control cannot be exercised.

`evidence.json` records all commands, return codes and output, source/tool/
library hashes, exported paths, actual compiler header dependencies, loaded
library paths and each positive/negative result. Only after all eleven cases
and CTest pass does it report `G1_PROBE_PASSED`. The positive executable alone
does not establish the complete gate.

This proof does not cover IP configuration ranges, parameter freezing, timing
views, reset/cancellation semantics, the independent ISA reference, RTL or a
second host/Windows. Those retain their separate acceptance work.
