# CPU debug gate

The SystemC CPU view in `kalam/cpu/views.hpp` implements the owner-side
operations. The stopped values and refusal types in `kalam/cpu/debug.hpp`
require only standard C++ and the ISA state types. Spec v1.2 governs the
chip reset, hold and instruction behavior.

Enable the gate before elaboration with `enable_debug_gate(reader, attach,
exit_reader)`. The reader returns the word at the aligned fetch PC, with
the same IMEM aliasing as the hardware port, or an empty result if the
word is unavailable. It must be side-effect free. The optional EXIT code
reader exposes the platform's full-width result. The gate requires UT or
LT quantum 1 and should be selected for all runs the owner wants to compare
under the same gate schedule, including uninterrupted runs. The caller
owns the CPU and joins any interrupt producer before destroying it.

The host starts the kernel and checks `at_gate()` when it returns. It drains
current-time activity, settles participants through the reported edge and
drains again before calling `prepare_gate()`. A returned snapshot is a
stop. A prepared gate without a snapshot is ready for release. The owner
can use `inspect()` at a stop and passes the whole token to each mutation.
The snapshot's register file is absent if execution failed before reset
initialized it. A failed cycle's speculative state is excluded from the
last settled snapshot.

Use `resume()` to arm a stopped gate. Then use `prepare_gate()` or go
straight to `release_gate()`. Release can return another stop if an
interrupt or point intervenes. Only a successful release notifies the
private event, once, at the current time. Terminal arrivals require
preparation to obtain their final snapshot. The gated thread returns on
budget, EXIT or failure and leaves final kernel shutdown to the owner.
A synchronized chip reset or a new synchronized boot hold that resets the
core starts a new epoch and permits the next architectural halt to be
reported. Boot hold restarts the CPU at PC zero when released, as RST-02
requires. The debugger cannot clear a strict halt by editing or stepping.
The only cross-thread operation is `request_halt_all()`.

The CPU accepts up to 64 points. Execute points stop before preview and data
points match the enabled bytes of the instruction's pending data access.
Resume bypasses an execute or data stop already reported for the current
instruction. The next instruction is checked again. Invalidating a preview
also rechecks its data access. The preview is pure. Admission uses the real fetch port
once, verifies that it agrees with the preview and consumes that issue
through the usual retirement path. Register writes invalidate the cached
issue and count as stopped edits. `invalidate_preview()` lets a binding
record an accepted memory edit or image replacement. Actual memory-write
admission and protocol/client integration belong to their respective owners.

The root build registers `cpu_debug` with CTest when the real decoded
platform target is available. It runs the UT/LT case matrix and compares
the traces using the root-built executable. The standalone command also
compiles and tests the isolated faults. Use the managed interpreter and
a scratch build directory:

```sh
python3 -B tests/cpu/run_debug_checks.py --build-dir /tmp/kalam-debug-checks
```
