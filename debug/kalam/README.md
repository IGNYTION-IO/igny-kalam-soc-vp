# CPU debug binding

The binding translates the debugger's RV32I requests to the settled CPU
gate. Spec v1.2.1 governs the CPU and platform. The platform owns the runtime
and its original budget. Construct the binding with the platform before
elaboration and keep the platform alive until all interrupt producers stop.

The owner drives `advance()` once per logical gate. It drains current-time
activity, settles the platform, drains again, and prepares or releases the
CPU. When a stop is already published, `advance()` returns the parked
snapshot without calling the kernel. Register and memory inspection follow
the same flow at UT and LT quantum 1. Only `request_halt_all()` may be called
off the owner thread.

A session can pass the returned snapshots to its stop sink and call
`advance()` again after a resume is accepted. The binding does not own a
TCP listener, choose a port, create a SystemC kernel, or load firmware.
The test composition gives one session a loopback socket. Production runner
startup and debugger attach are a separate integration.

The descriptor lists canonical IMEM, DMEM, and constructed peripheral
windows. Exact reads use debug transport only. Unavailable windows and
write-only or undefined registers refuse reads, and a value watch must
first admit a readable value. Access watches do not need read permission.
The binding exposes no stopped-memory writer or software-patch capability.

To link the binding into a composition, add this directory after creating
the `riscv_rsp` and `kalam_platform_decoder` targets. Link
`kalam_debug_binding` from the composition. The managed platform and CPU
inherit their existing build settings.

The tests under `tests/debug/binding` reuse the compile and link settings
of `kalam_simctl_integration_test` from a managed root build with compile
commands exported. Configure that build using the existing platform
instructions. To exercise the binding, pass the build directory to
`tests/debug/binding/run.py --build <directory>`. Optional arguments
`--rsp-build` and `--gdb` run managed GDB over loopback with separately
built RSP libraries. `--firmware` compares ordinary and gated execution of
the same compiled binary, and `--mutations` checks that the proof catches
a missing drain and stop-time or read-side effects.
