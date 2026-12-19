# Your core blocks inside the chip

Four blocks of the core can run as your own SystemVerilog while the rest of the chip runs real
firmware:

| Block | What it does | Ports |
| --- | --- | --- |
| `imm_gen` (B4) | The immediate generator: the instruction's immediate, sign-extended, laid out as `imm_type_i` says | `insn_i[31:0]`, `imm_type_i` (`rv32i_pkg::imm_type_e`: I, S, B, U, J), `imm_o[31:0]` |
| `alu` (B6) | The whole ALU: `res_o` is `a_i` and `b_i` combined by the operation `op_i` | `a_i[31:0]`, `b_i[31:0]`, `op_i` (`rv32i_pkg::alu_op_e`: ADD, SUB, SLL, SLT, SLTU, XOR, SRL, SRA, OR, AND), `res_o[31:0]` |
| `alu_adder` (inside B6) | The ALU's adder: `sum_o = a_i + b_i`, or `a_i - b_i` when `sub_i = 1` | `a_i[31:0]`, `b_i[31:0]`, `sub_i`, `sum_o[31:0]` |
| `br_cmp` (B7) | The branch comparator: is the branch taken? | `a_i[31:0]` (rs1), `b_i[31:0]` (rs2), `op_i` (`rv32i_pkg::br_op_e`), `taken_o` |

Each block runs in one of three views:

- **model:** the C++ model. This is the default, and the chip then behaves exactly as without
  this page.
- **rtl:** your RTL, compiled by Verilator. The core uses its answers everywhere: register
  results, immediates, load and store addresses, jump targets and branch decisions.
- **shadow:** your RTL and the model side by side, on the same inputs. The core uses your RTL's
  answer, and the run stops at the first output where the two differ.

Shadow is the one to start with: it tells you which instruction your block got wrong.

**The ALU and its adder.** `alu_adder` is the adder inside `alu`, and their views work together as
in DKSF's kit:

- `views.alu=model` (the default): the model ALU, which uses the `alu_adder` view for additions and
  subtractions. This is how you try your adder on its own.
- `views.alu=rtl`: your whole ALU, with the adder in its own file list (section 2). The
  `alu_adder` view is then not used.
- `views.alu=shadow`: your ALU and the model ALU side by side; the model ALU's additions use the
  `alu_adder` view. With `views.alu_adder=rtl` a wrong adder therefore shows in `alu.res_o` as the
  `model` value; with `views.alu_adder=shadow` the adder is checked first and named itself.

First set up the shell, build the project and build the firmware demos: steps 3, 5 and 6 of
[Getting started](GETTING_STARTED.md). Every command below runs from the repository root. The
[cheat sheet](CHEATSHEET.md) has the commands on one page.

## 1. Write your block

**A whole block.** Write `alu_adder.sv` or `br_cmp.sv` with the module name and ports in the
table above. It may import `rv32i_pkg` (the build always compiles
[`rtl/pkg/rv32i_pkg.sv`](../rtl/pkg/rv32i_pkg.sv)). The reference versions are in
[`rtl/core/`](../rtl/core/).

**A sub-block inside the ALU.** The reference ALU, [`rtl/core/alu.sv`](../rtl/core/alu.sv), is
built from four sub-blocks: `alu_adder`, `alu_shifter`, `alu_logic` and `alu_slt`. Their ports are
in the reference files next to it. To try only your shifter, for example, write `alu_shifter.sv`
with the same module name and ports, and build the ALU from the reference files with yours in place
of that one (section 2).

**Your Week 1 adder or comparator.** They have their own ports, so a wrapper in
[`rtl/core/week1/`](../rtl/core/week1/) gives them the block's ports: `week1/alu_adder.sv` uses
your `adder #(.W(32))` (ports `a`, `b`, `cin`, `sum`, `cout`), and `week1/br_cmp.sv` uses your
`comparator #(.W(32))` (ports `a`, `b`, `is_signed`, `lt`, `eq`, `gt`). You do not edit the
wrappers. `week1/alu_adder.sv` leaves your `cout` unconnected, so it cannot show a wrong carry out;
[`week1_split/alu_adder.sv`](../rtl/core/week1_split/) uses two 16-bit copies of your adder and can.
The [Week 1 lab](WEEK1_LAB.md) goes through both, step by step.

## 2. Build the chip with it

Tell the build which files make up the block, in compile order, separated by `;`. Paths are
absolute or relative to the repository root. For a whole block:

```sh
igny run cmake -S . -B "$BUILD" -DKALAM_RTL_SRC_br_cmp="$HOME/my-rtl/br_cmp.sv"
igny run cmake --build "$BUILD" -j8
```

For the whole ALU, list `alu.sv` and its four sub-blocks. To use your own sub-block, put your file
in place of the reference one; here your shifter:

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_alu="rtl/core/alu.sv;rtl/core/alu_adder.sv;$HOME/my-rtl/alu_shifter.sv;rtl/core/alu_logic.sv;rtl/core/alu_slt.sv"
igny run cmake --build "$BUILD" -j8
```

The adder inside the ALU is the one in this list. `KALAM_RTL_SRC_alu_adder` sets only the adder
used by the `alu_adder` view.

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

To check one block on its own, without building the rest, build its lint target,
`kalam_rtl_<block>_lint`:

```sh
igny run cmake --build "$BUILD" --target kalam_rtl_br_cmp_lint
```

For the ALU, `kalam_rtl_alu_lint` checks `alu.sv` together with its sub-blocks.

To go back to the reference block, remove your setting: `igny run cmake -S . -B "$BUILD"
-UKALAM_RTL_SRC_br_cmp`, then build again.

## 3. Run firmware with it

Choose the view with `--set views.<block>=<view>`, as in DKSF's `kalam.toml`:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD" --set views.br_cmp=shadow
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset ut --build "$BUILD" \
  --set views.alu=shadow --set views.imm_gen=shadow --set views.br_cmp=shadow
```

`--preset ut` runs untimed and `--preset lt` loosely timed; your block gives the same answers at
both. When a run passes, its result line ends with the views it used, for example
`views: alu=shadow br_cmp=shadow imm_gen=shadow`. A correct block gives the same output and the same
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

The ALU is compared as a whole, so a wrong sub-block shows as `alu.res_o`, and the instruction
tells you which sub-block it was. A shifter whose right shifts use only the low four bits of the
shift amount stops `counters` here:

```text
kalam-vp: SHADOW alu.res_o rtl=0xa model=0x0 at cycle 147, pc=0x0000002c preset=lt (loosely timed) …
```

The listing has `srl a5,a0,a4` at `0x2c`: a right shift, so the shifter. Shifting `0xa` right by
16 gives `0`, but the shifter used only the low four bits of 16, and returned `0xa` unshifted.

The immediate generator works the same way. One that lays out store (S-type) immediates like I-type
ones stops at the first store:

```text
kalam-vp: SHADOW imm_gen.imm_o rtl=0x14 model=0x8 at cycle 11, pc=0x0000005c preset=lt (loosely timed) …
```

At `0x5c` the listing has `sw s4,8(sp)`: the offset is 8, but the block returned the bits where an
I-type immediate would be, which hold the register number of `s4`, 20 (`0x14`).

The runner then exits with code **5**. Through `igny run` you see `Script failed (exit code 5)`
and status 1; see "The result line and exit codes" in [`vp/README.md`](../vp/README.md) for
scripts that need the code itself.

In `rtl` view there is no model to compare with, so a wrong block shows only in what the
firmware does. It may print different values or end with a FAIL or BUDGET result, but it can also
still PASS: a wrong branch can, for example, just cut a delay loop short, and the shifter above
prints `C=00000000000a000a` instead of `C=000000000000000a` and passes. Compare the counts with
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

The immediate generator above halts `counters` with `cause=misaligned_store pc=0x00000074` in `rtl`
view: the store address it computed is not a multiple of 4.

Firmware can also halt the CPU on purpose, with `ecall`, so a HALT is not always your block's
fault. Run the same program with the `model` view to tell.

## Limits

- Only `imm_gen`, `alu`, `alu_adder` and `br_cmp` can be swapped so far. Other blocks in DKSF's
  `[views]`, such as `gpio` or `decoder`, are refused with a message.
- The ALU's other sub-blocks, `alu_shifter`, `alu_logic` and `alu_slt`, have no view of their own:
  you swap them inside `alu` (section 2), and shadow names `alu.res_o`.
- A block's view is chosen when the run starts and stays for the whole run.
