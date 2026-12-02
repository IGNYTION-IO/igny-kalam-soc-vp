# Remote protocol qualification

The standalone CMake project in this directory builds the reusable protocol
and executable synthetic targets without a simulation SDK. It does not
modify or run the platform, CPU, firmware or other owners' tests.

Use the managed CMake and Make executables and a separate build directory:

```sh
cmake -S tests/debug -B /tmp/riscv-rsp-build -G 'Unix Makefiles' -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/riscv-rsp-build -j 4
ctest --test-dir /tmp/riscv-rsp-build --output-on-failure
```

`rsp_frame`, `rsp_schema` and `rsp_session` run without sockets.
`rsp_transport` binds localhost and verifies the OS-assigned port, fixed-port
collision refusal and loopback restriction. `RSP_SANITIZE=ON` enables address
and undefined-behavior sanitizers for the core and its consumers.

Run the independent byte client and managed GDB 15.1 against the **compiled
server**, replacing the GDB path with the managed executable:

```sh
python3 -B tests/debug/client_checks.py --server /tmp/riscv-rsp-build/rsp_synthetic_server --gdb /absolute/path/to/riscv-none-elf-gdb --scratch /tmp/riscv-rsp-clients
python3 -B tests/debug/audit.py --selftest --source debug/rsp --build /tmp/riscv-rsp-build
python3 -B tests/debug/mutations.py --source debug/rsp --scratch /tmp/riscv-rsp-mutations
```

The client suite uses the same register/memory/hart/transport assertions for
RV32I and RV32E. It keeps raw RX/TX byte logs, exact GDB command arrays, GDB
output and final target state in each named case directory. No client packet
codec from the library is reused by the independent byte client.

The synthetic target is a small scripted machine, not an ISA interpreter or
an independent CPU reference. PC 0 accesses a watched location, PC 4 applies
a second effect, and PC 8 exits; an EXIT-specific program instead executes
a NOP then the terminal store. It exposes deliberate missing-map, unreadable
value, permissive-watch and post-commit-stop faults for negative tests.
Separate direct-client cases leave hit points installed and test exactly-once
step/resume behavior. Software-patch leases and atomic writes are provided by
this target only. Their test success grants no capability to a real binding.

`permissive_target` is a separate admission probe: it accepts the restricted
operations and counts every call at entry, without duplicating protocol
refusals. The tests require zero calls for terminal mutations, point capacity,
memory permissions and the read-only monitor allow-list. Each protocol guard
is removed independently by the mutation suite.

The capacity-recovery client pipelines register queries until the output
bound is reached. The synthetic composition catches the capacity exception,
takes the lost-client halt/cleanup path, closes that connection and admits a
fresh client after settlement. The test checks point cleanup, fresh ACK mode
and unchanged execution rather than accepting a terminated composition.

The audit records the actual compiler header closure in
`include-closure.json` and checks compile/link metadata. Its product-name
exception covers only the mandatory source comment banner. Mutation tests
copy sources into their own scratch tree, compile each mutant and require
the intended assertion to fail; a compiler error does not count as detection.

The root build registers the core protocol tests when this directory is
present. Run the client, audit and mutation commands explicitly.
