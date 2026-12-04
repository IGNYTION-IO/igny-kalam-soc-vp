# Your core blocks inside the chip

Two blocks of the core can run as your own SystemVerilog while the rest of the chip runs real
firmware:

| Block | What it does | Ports |
| --- | --- | --- |
| `alu_adder` (B6 sub-block) | The ALU's adder: `sum_o = a_i + b_i`, or `a_i - b_i` when `sub_i = 1` | `a_i[31:0]`, `b_i[31:0]`, `sub_i`, `sum_o[31:0]` |
| `br_cmp` (B7) | The branch comparator: is the branch taken? | `a_i[31:0]` (rs1), `b_i[31:0]` (rs2), `op_i` (`rv32i_pkg::br_op_e`), `taken_o` |

Each block runs in one of three views:

- **model:** the C++ model. This is the default, and the chip then behaves exactly as without
  this page.
- **rtl:** your RTL, compiled by Verilator. The core uses its answers everywhere: register
  results, load and store addresses, jump targets and branch decisions.
- **shadow:** your RTL and the model side by side, on the same inputs. The core uses your RTL's
  answer, and the run stops at the first output where the two differ.

Shadow is the one to start with: it tells you which instruction your block got wrong.

First set up the shell, build the project and build the firmware demos: steps 3, 5 and 6 of
[Getting started](GETTING_STARTED.md). Every command below runs from the repository root.

## 1. Write your block

**A whole block.** Write `alu_adder.sv` or `br_cmp.sv` with the module name and ports in the
table above. It may import `rv32i_pkg` (the build always compiles
[`rtl/pkg/rv32i_pkg.sv`](../rtl/pkg/rv32i_pkg.sv)). The reference versions are in
[`rtl/core/`](../rtl/core/).

**Your Week 1 adder or comparator.** They have their own ports, so a wrapper in
[`rtl/core/week1/`](../rtl/core/week1/) gives them the block's ports: `week1/alu_adder.sv` uses
your `adder #(.W(32))` (ports `a`, `b`, `cin`, `sum`, `cout`), and `week1/br_cmp.sv` uses your
`comparator #(.W(32))` (ports `a`, `b`, `is_signed`, `lt`, `eq`, `gt`). You do not edit the
wrappers.

## 2. Build the chip with it

Tell the build which files make up the block, in compile order, separated by `;`. Paths are
absolute or relative to the repository root. For a whole block:

```sh
igny run cmake -S . -B "$BUILD" -DKALAM_RTL_SRC_br_cmp="$HOME/my-rtl/br_cmp.sv"
igny run cmake --build "$BUILD" -j8
```

For your Week 1 blocks, list the wrapper first, then your files and every file they use:

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_alu_adder="rtl/core/week1/alu_adder.sv;$HOME/week1/rtl/adder.sv;$HOME/week1/rtl/fa.sv" \
  -DKALAM_RTL_SRC_br_cmp="rtl/core/week1/br_cmp.sv;$HOME/week1/rtl/comparator.sv"
igny run cmake --build "$BUILD" -j8
```

Verilator reads your files when the build is configured. If it finds an error or a warning in
them, the configure step stops with Verilator's message, naming the file and line, and so does
every build until the file is fixed. Two warnings come up often:

- **`DECLFILENAME`:** a file must be named after the module in it, `adder.sv` for
  `module adder`.
- **`UNUSEDSIGNAL`:** a signal is declared but never read. Remove it or use it. If you keep it on
  purpose, waive the warning around its declaration only:

  ```systemverilog
  /* verilator lint_off UNUSEDSIGNAL */
  logic spare;
  /* verilator lint_on UNUSEDSIGNAL */
  ```

To check one block on its own, without building the rest:

```sh
igny run cmake --build "$BUILD" --target kalam_rtl_br_cmp_lint
```

To go back to the reference block, remove your setting: `igny run cmake -S . -B "$BUILD"
-UKALAM_RTL_SRC_br_cmp`, then build again.

## 3. Run firmware with it

Choose the view with `--set views.<block>=<view>`, as in DKSF's `kalam.toml`:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD" --set views.br_cmp=shadow
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset ut --build "$BUILD" \
  --set views.alu_adder=shadow --set views.br_cmp=shadow
```

`--preset ut` runs untimed and `--preset lt` loosely timed; your block gives the same answers at
both. When a run passes, its result line ends with the views it used, for example
`views: alu_adder=shadow br_cmp=shadow`. A correct block gives the same output and the same
counts as the model.

The runner checks that the chip used the views you asked for. If you ask for `rtl` or `shadow` of
a block the build left out, the run is refused before it starts and the message says how to add
the block. All the runner's options are in [`vp/README.md`](../vp/README.md).

## 4. Read a shadow mismatch

When your block and the model disagree, the run stops at that instruction:

```text
kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x1 at cycle 57, pc=0x00000044 preset=lt (loosely timed) …
```

This line reads:

- **`br_cmp.taken_o`:** the block and the output port that differ;
- **`rtl=0x0 model=0x1`:** your RTL said "not taken", but the branch should have been taken;
- **`at cycle 57, pc=0x00000044`:** when it happened, and the address of the instruction. Find it
  in the firmware's listing, `"$BUILD/fw/counters.lst"`, to see which branch it was and what its
  operands were.

The runner then exits with code **5**. Through `igny run` you see `Script failed (exit code 5)`
and status 1; see "The result line and exit codes" in [`vp/README.md`](../vp/README.md) for
scripts that need the code itself.

In `rtl` view there is no model to compare with, so a wrong block shows only in what the
firmware does. It may print different values or end with a FAIL or BUDGET result, but it can also
still PASS: a wrong branch can, for example, just cut a delay loop short. Compare the counts with
a `model` run, and use `shadow` to find the instruction.

A wrong block can also halt the CPU. The run then ends with a HALT result and exit code **6**.
For example, an adder that drops the carry into bit 5 sends `counters` here, at both presets:

```text
kalam-vp: HALT cause=illegal pc=0xfffffff8 instret=40 preset=lt (loosely timed) cycles=46 instret=40 … views: alu_adder=rtl
```

- **`cause`:** what the CPU refused: `ecall` or `ebreak`, an `illegal` instruction, or a
  `misaligned_load`, `misaligned_store` or `misaligned_target` (an address that is not a
  multiple of 4).
- **`pc`:** the instruction it refused. If it is in the firmware's `.lst`, that is the
  instruction. If it is outside the program, as here, a jump went to a wrong address, which the
  adder computes: `shadow` finds the instruction that computed it.
- **`instret`:** how many instructions completed before it.

Firmware can also halt the CPU on purpose, with `ecall`, so a HALT is not always your block's
fault. Run the same program with the `model` view to tell.

## Limits

- Only `alu_adder` and `br_cmp` can be swapped so far. Other blocks in DKSF's `[views]`, such as
  `gpio` or `decoder`, are refused with a message.
- A block's view is chosen when the run starts and stays for the whole run.
