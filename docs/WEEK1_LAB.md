# Week 1 lab: your adder and comparator inside the chip

In this lab you put a Week 1 adder and comparator into the Kalam-SoC chip and run a real program on
them. First the blocks are correct. Then you swap in blocks with a bug, see how the program fails,
and find the exact instruction that went wrong.

Every command runs from the repository root. The outputs on this page are real. Long result lines
are cut with `...`.

| Part | What you do | What you see |
| --- | --- | --- |
| [1](#1-set-up) | Set up and build | |
| [2](#2-run-the-program-on-the-model) | Run the program on the C++ model | 22 checks `ok`, `PASS` |
| [3](#3-swap-in-correct-blocks) | Swap in a correct adder and comparator | The same result |
| [4](#4-swap-in-an-adder-with-a-bug) | Swap in an adder with a bug | `FAIL`, then the exact instruction |
| [5](#5-swap-in-a-comparator-with-a-bug) | Swap in a comparator with a bug | Checks 15 to 18 fail |
| [6](#6-a-bug-that-hides-the-carry-out) | Break only the carry out | `PASS`, until you use another wrapper |
| [7](#7-use-your-own-files) | Use your own files | |
| [8](#8-go-back-to-the-reference-blocks) | Go back to the reference blocks | |

## The idea

**The chip.** Two blocks of the CPU matter here:

- `alu_adder` adds and subtracts. The CPU uses it for `add`, `sub` and `addi`, and also for load
  and store addresses and jump targets.
- `br_cmp` compares two registers and decides whether a branch is taken.

**Two steps, always.** To swap a block you do two things:

1. **Build:** tell the build which SystemVerilog files make up the block.
2. **Run:** choose which version of the block this run uses, its *view*.

| View | The chip uses | Use it to |
| --- | --- | --- |
| `model` | The C++ model. This is the default | See the correct result |
| `rtl` | Your SystemVerilog | See what a program does with your block |
| `shadow` | Your SystemVerilog, checked against the model at every step | Find the first wrong instruction |

Building your block in is not enough: without `--set views.<block>=...`, the run still uses the
model.

**The wrapper.** Your Week 1 `adder` has its own ports (`a`, `b`, `cin`, `sum`, `cout`). The chip
expects a block named `alu_adder` with other ports. A small *wrapper* file connects the two. You do
not edit the wrappers:

| Wrapper | What it does with your module |
| --- | --- |
| `rtl/core/week1/alu_adder.sv` | One 32-bit `adder`. Your `cout` is not connected |
| `rtl/core/week1_split/alu_adder.sv` | Two 16-bit `adder`s. The `cout` of the low half is the `cin` of the high half |
| `rtl/core/week1/br_cmp.sv` | One 32-bit `comparator` |

**The program.** [`fw/demos/week1_arith.c`](../fw/demos/week1_arith.c) runs 22 small checks and
prints one line for each:

| Checks | Instruction | Block |
| --- | --- | --- |
| 1 to 6 | `add` | `alu_adder` |
| 7 to 10 | `sub` | `alu_adder` |
| 11, 12 | `addi` | `alu_adder` |
| 13, 14 | `beq`, `bne` | `br_cmp` |
| 15 to 18 | `blt`, `bge` (signed) | `br_cmp` |
| 19 to 22 | `bltu`, `bgeu` (unsigned) | `br_cmp` |

The comment at the top of the file says what each check is about.

## 1. Set up

Install the tools and clone the repository once, with steps 1 to 4 of
[Getting started](GETTING_STARTED.md). If you already have a clone, update it:

```sh
git pull
```

In every new shell, from the repository root:

```sh
igny init
export CRUCIBLE_ENV=kalam-vp
export PYTHONDONTWRITEBYTECODE=1
export BUILD="$PWD/../igny-kalam-soc-vp-build"
```

Build the chip and the firmware:

```sh
igny run cmake -S . -B "$BUILD" -UKALAM_RTL_SRC_alu_adder -UKALAM_RTL_SRC_br_cmp
igny run cmake --build "$BUILD" -j8
igny run make -C fw BUILD="$BUILD/fw"
```

The two `-U` options remove blocks that you may have swapped in earlier. In a new build folder they
change nothing.

## 2. Run the program on the model

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD"
```

```text
 1 ok
 2 ok
 ...
22 ok
kalam-vp: PASS exit=0 preset=lt (loosely timed) cycles=1097 instret=1092 ...
```

This is the correct result. `instret=1092` is the number of instructions that the CPU completed.
Remember this number: a correct block must give the same one.

## 3. Swap in correct blocks

The repository has a correct Week 1 adder and comparator in
[`tests/core_blocks/student/`](../tests/core_blocks/student/). Build the chip with them. List the
wrapper first, then your file, with `;` between them:

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_alu_adder="rtl/core/week1/alu_adder.sv;tests/core_blocks/student/adder.sv" \
  -DKALAM_RTL_SRC_br_cmp="rtl/core/week1/br_cmp.sv;tests/core_blocks/student/comparator.sv"
igny run cmake --build "$BUILD" -j8
```

Run the program with both blocks in `shadow` view:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=shadow --set views.br_cmp=shadow
```

```text
 ...
22 ok
kalam-vp: PASS exit=0 preset=lt (loosely timed) cycles=1097 instret=1092 ... views: alu_adder=shadow br_cmp=shadow
```

The end of the line names the views, so you can see that the run used your blocks. The counts are
the same as in part 2.

## 4. Swap in an adder with a bug

[`tests/core_blocks/planted/adder.sv`](../tests/core_blocks/planted/adder.sv) has one bug: the carry
into bit 5 is lost. Build the chip with it:

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_alu_adder="rtl/core/week1/alu_adder.sv;tests/core_blocks/planted/adder.sv"
igny run cmake --build "$BUILD" -j8
```

**First in `rtl` view.** The program runs on the wrong adder:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=rtl
```

```text
 1 FAIL
 2 FAIL
 3 FAIL
 4 FAIL
 5 FAIL
 6 FAIL
1 FAIL
 7 ok
1 ok
1 FAIL
 8 FAIL
 9 ok
1 ok
 ...
kalam-vp: FAIL exit=1 preset=lt (loosely timed) cycles=1174 instret=1169 ... views: alu_adder=rtl
Script failed (exit code 1) ...
```

- `exit=1` is the number of the first check that failed.
- The line numbers are wrong too. The program itself also adds, to count the checks and to print
  them, and it does so with the same wrong adder. So in `rtl` view you see **that** something is
  wrong, but you cannot trust everything that is printed.
- `Script failed` is how `igny` reports a run that did not pass. Here it is the expected result.

**Then in `shadow` view.** The run stops at the first wrong sum:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=shadow
```

```text
kalam-vp: SHADOW alu_adder.sum_o rtl=0xffe0 model=0x10000 at cycle 19, pc=0x000000b8 ...
Script failed (exit code 5) ...
```

Read it like this:

| Part | Meaning |
| --- | --- |
| `alu_adder.sum_o` | The block and the output that is wrong |
| `rtl=0xffe0` | What your adder answered |
| `model=0x10000` | What is correct |
| `pc=0x000000b8` | The address of the instruction |

**Find the instruction.** The build wrote a listing of the program. Look up the address `b8`:

```sh
grep ' b8:' "$BUILD/fw/week1_arith.lst"
```

```text
  b8:	00b50533          	add	a0,a0,a1
```

It is the `add` of check 1, `0xffff + 1`. The carry must travel from bit 0 up to bit 16. Your adder
answered `0xffe0`: bits 0 to 4 are correctly 0, but bits 5 to 15 are still 1. So the carry got lost
on its way into **bit 5**. That is the bug.

## 5. Swap in a comparator with a bug

[`tests/core_blocks/planted/comparator.sv`](../tests/core_blocks/planted/comparator.sv) has one bug:
it ignores `is_signed` and always compares unsigned.

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_br_cmp="rtl/core/week1/br_cmp.sv;tests/core_blocks/planted/comparator.sv"
igny run cmake --build "$BUILD" -j8
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.br_cmp=rtl
```

```text
 ...
14 ok
15 FAIL
16 FAIL
17 FAIL
18 FAIL
19 ok
 ...
kalam-vp: FAIL exit=15 preset=lt (loosely timed) cycles=1145 instret=1140 ... views: br_cmp=rtl
```

This time the printed numbers are right, because the adder in this run is the model: only
`views.br_cmp` was set. Exactly the **signed** branches fail, checks 15 to 18. The unsigned ones,
19 to 22, are `ok`. The pattern already points at the bug.

Now in `shadow` view:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.br_cmp=shadow
grep ' 130:' "$BUILD/fw/week1_arith.lst"
```

```text
 ...
14 ok
kalam-vp: SHADOW br_cmp.taken_o rtl=0x0 model=0x1 at cycle 661, pc=0x00000130 ...
```

```text
 130:	00c7c463          	blt	a5,a2,138 <branch_check+0x60>
```

It is the `blt` of check 15, "is -1 less than 1?". The answer must be yes (`model=0x1`). As an
unsigned number, -1 is `0xffffffff`, the largest one, so your comparator said no (`rtl=0x0`).

## 6. A bug that hides: the carry out

In this part you make the bug yourself. Copy the correct adder to a folder of your own:

```sh
mkdir -p "$HOME/week1-lab"
cp tests/core_blocks/student/adder.sv "$HOME/week1-lab/adder.sv"
```

Open `week1-lab/adder.sv` in your home folder, and change the last `assign`. The carry out becomes
the signed-overflow flag, which is an easy mistake to make:

```systemverilog
  assign cout = carry[W];                  // before
  assign cout = carry[W] ^ carry[W-1];     // after
```

Or let this command change it:

```sh
sed -i 's/assign cout = carry\[W\];/assign cout = carry[W] ^ carry[W-1];/' "$HOME/week1-lab/adder.sv"
```

**With the `week1` wrapper:**

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_alu_adder="rtl/core/week1/alu_adder.sv;$HOME/week1-lab/adder.sv"
igny run cmake --build "$BUILD" -j8
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=shadow
```

```text
 ...
22 ok
kalam-vp: PASS exit=0 preset=lt (loosely timed) cycles=1097 instret=1092 ... views: alu_adder=shadow
```

All 22 checks pass, and `shadow` finds nothing. But the adder is wrong! This wrapper does not
connect `cout`, so no program can ever see it.

**With the `week1_split` wrapper.** Only the first file name changes:

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_alu_adder="rtl/core/week1_split/alu_adder.sv;$HOME/week1-lab/adder.sv"
igny run cmake --build "$BUILD" -j8
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=shadow
grep ' 158:' "$BUILD/fw/week1_arith.lst"
```

```text
kalam-vp: SHADOW alu_adder.sum_o rtl=0xfff00f0 model=0x100000f0 at cycle 9, pc=0x00000158 ...
```

```text
 158:	ff010113          	addi	sp,sp,-16
```

Now the bug shows at once, even before check 1. The instruction makes room on the stack:
`0x10000100 - 16`. The low 16 bits are right (`00f0`). The high 16 bits are one too small (`0fff`
in place of `1000`), because the low half did not pass on its carry.

**In `rtl` view** this bug gives no useful message at all. The stack pointer is wrong, so the
program gets lost before it prints anything. `--max-cycles` stops the run early:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=rtl --max-cycles 20000
```

```text
kalam-vp: BUDGET no EXIT within --max-cycles 20000 preset=lt (loosely timed) cycles=20000 ...
```

**What to remember:** a test can only find a bug in a signal that the test can see.

## 7. Use your own files

Put your files in place of the ones above. List the wrapper first, then your module and **every
file it uses**. For example, if your `adder.sv` uses a full adder in `fa.sv`:

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_alu_adder="rtl/core/week1_split/alu_adder.sv;$HOME/week1/rtl/adder.sv;$HOME/week1/rtl/fa.sv" \
  -DKALAM_RTL_SRC_br_cmp="rtl/core/week1/br_cmp.sv;$HOME/week1/rtl/comparator.sv"
igny run cmake --build "$BUILD" -j8
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=shadow --set views.br_cmp=shadow
```

Your modules need these names and ports:

```systemverilog
module adder      #(parameter int W = 8) (input  logic [W-1:0] a, b, input logic cin,
                                          output logic [W-1:0] sum, output logic cout);
module comparator #(parameter int W = 8) (input  logic [W-1:0] a, b, input logic is_signed,
                                          output logic lt, eq, gt);
```

Use `logic` ports. The wrapper sets `W`, so write your module for any width, not only for 8 bits.

**When you change your file,** you only need to build and run again. You do not need the first
command again.

A good order to work in:

1. Run in `shadow` view. If it stops, read the line, find the instruction in the listing, fix your
   file, build, and run again.
2. When `shadow` passes, run in `rtl` view. It must print 22 times `ok`, and `instret=1092`.
3. Use the `week1_split` wrapper for the adder, so that your `cout` is tested too.

## 8. Go back to the reference blocks

Your files stay in the build folder's settings until you remove them. This brings back the
reference blocks:

```sh
igny run cmake -S . -B "$BUILD" -UKALAM_RTL_SRC_alu_adder -UKALAM_RTL_SRC_br_cmp
igny run cmake --build "$BUILD" -j8
igny run vp/kalam_vp.py run "$BUILD/fw/week1_arith.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=shadow --set views.br_cmp=shadow
```

The last line must be `PASS` again. The lab never changes a file of the repository: `git status`
shows nothing new.

## If something goes wrong

| What you see | What it means |
| --- | --- |
| The bug does not show: everything is `ok` | Check the end of the result line. If it has no `views:`, you forgot `--set views...=rtl` or `=shadow` |
| `Cannot find file containing module: 'adder'` | You listed the wrapper without your own file. List both, wrapper first |
| `%Warning-DECLFILENAME` | The file must have the name of the module in it: `adder.sv` for `module adder` |
| `%Warning-UNUSEDSIGNAL` | A signal, or one bit of it, is never used. Often this is a real mistake in your block. See section 2 of [Your core blocks inside the chip](CORE_BLOCKS.md) |
| `BUDGET no EXIT within ...` | The program never reached its end. Use `shadow` to find the first wrong instruction |
| `HALT cause=illegal` or `misaligned_...` | A wrong sum sent the CPU to a wrong address. Use `shadow` |
| `ctest` reports `rtl_core_blocks` as failed | A block with a bug is still built in. This test is there to notice that. Do part 8, and it passes again |
| `BUILD` is empty, or a file is not found | You opened a new shell. Run the four lines of part 1 again |

More about views, the ALU and its other sub-blocks: [Your core blocks inside the
chip](CORE_BLOCKS.md). Every option of the runner: [`vp/README.md`](../vp/README.md).
