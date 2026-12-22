# DKSF-VP cheat sheet

Every command on one page. Run them from the repository root. The guides explain each step:
[Getting started](GETTING_STARTED.md) and [Your core blocks inside the chip](CORE_BLOCKS.md).

## Once per machine

Add the CMake tool definition first (step 2 of [Getting started](GETTING_STARTED.md)), then:

```sh
igny init
igny cache sync
igny env create kalam-vp
igny tool install systemc --version 3.0.2 --env kalam-vp
igny tool install verilator --version 5.052 --env kalam-vp
igny tool install cmake --version 4.4.5 --env kalam-vp
igny tool install make --version 4.4.1 --env kalam-vp
igny compiler install riscv-none-elf-gcc --version 14.2.0 --env kalam-vp
```

On Windows, work inside WSL 2 and clone into your Linux home folder (`cd ~`), not under `/mnt/c`.

```sh
git clone https://github.com/IGNYTION-IO/igny-kalam-soc-vp.git
cd igny-kalam-soc-vp
```

## In every new shell

```sh
igny init
export CRUCIBLE_ENV=kalam-vp
export PYTHONDONTWRITEBYTECODE=1
export BUILD="$PWD/../igny-kalam-soc-vp-build"
```

## Build, test, run

```sh
igny run cmake -S . -B "$BUILD"
igny run cmake --build "$BUILD" -j8
igny run ctest --test-dir "$BUILD" -j8            # 100% tests passed
igny run make -C fw BUILD="$BUILD/fw"             # builds the six demos
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD"
# kalam-vp: PASS exit=0 preset=lt (loosely timed) cycles=350 instret=345 ...
```

`--preset ut` runs the same firmware untimed.

## Live demos

The live view needs a terminal, so these call the igny Python directly. In the counter, `6` counts
up, `7` counts down and `5` ends. `q` or Ctrl-C stops any demo.

```sh
PY="$HOME/Crucible/packages/igny_foundation_pkg_ubuntu_3.12.10.0/Python/bin/python3"
"$PY" -I -B vp/kalam_vp.py run "$BUILD/fw/toggle.elf" --preset lt --build "$BUILD" --interactive
"$PY" -I -B vp/kalam_vp.py run "$BUILD/fw/button_counter.elf" --preset lt --build "$BUILD" --interactive
"$PY" -I -B vp/kalam_vp.py run "$BUILD/fw/registers.elf" --preset lt --build "$BUILD" --interactive
```

## Swap a core block

Three core blocks can be swapped in the chip: `imm_gen` (B4), `alu` (B6) and `br_cmp` (B7). The
ALU's adder can also be swapped on its own, as `alu_adder`. Each block runs as `model` (the C++
model, the default), `rtl` or `shadow` (RTL and model side by side; the run stops at the first
difference). The RTL of `decoder`, `lsu`, `pc_unit` and `regfile` in `rtl/core/` is tested on its own
and is not in the chip yet.

**DKSF's reference RTL.** It is already built in; only the run changes:

```sh
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD" \
  --set views.alu=shadow --set views.imm_gen=shadow --set views.br_cmp=shadow
```

**Your own block.** Use the same module name and ports as DKSF's file for that block. Name your
files at configure time, build, then run:

```sh
igny run cmake -S . -B "$BUILD" -DKALAM_RTL_SRC_br_cmp="path/to/your/br_cmp.sv"
igny run cmake --build "$BUILD" -j8
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD" \
  --set views.br_cmp=shadow
```

For another block, change the name in both places: `KALAM_RTL_SRC_<block>` and
`views.<block>`. List several files in compile order, separated by semicolons.

**Your Week 1 adder and comparator.** They have their own module names and ports (`adder`,
`comparator`), so they go in through a wrapper from `rtl/core/week1/`: list the wrapper first,
then your files. The wrapper alone fails with `Cannot find file containing module: 'adder'`.
This example uses the correct Week 1 files that ship in `tests/core_blocks/student/`; put your
own files in their place:

```sh
igny run cmake -S . -B "$BUILD" \
  -DKALAM_RTL_SRC_alu_adder="rtl/core/week1/alu_adder.sv;tests/core_blocks/student/adder.sv" \
  -DKALAM_RTL_SRC_br_cmp="rtl/core/week1/br_cmp.sv;tests/core_blocks/student/comparator.sv"
igny run cmake --build "$BUILD" -j8
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=shadow --set views.br_cmp=shadow
# kalam-vp: PASS exit=0 preset=lt (loosely timed) cycles=350 instret=345 ...
```

**See shadow catch a bug.** `tests/core_blocks/planted/adder.sv` drops the carry into bit 5:

```sh
igny run cmake -S . -B "$BUILD" -UKALAM_RTL_SRC_br_cmp \
  -DKALAM_RTL_SRC_alu_adder="rtl/core/week1/alu_adder.sv;tests/core_blocks/planted/adder.sv"
igny run cmake --build "$BUILD" -j8
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=rtl
# kalam-vp: HALT cause=illegal pc=0xfffffff8 ...   (wrong sums, far from the bug)
igny run vp/kalam_vp.py run "$BUILD/fw/counters.elf" --preset lt --build "$BUILD" \
  --set views.alu_adder=shadow
# kalam-vp: SHADOW alu_adder.sum_o rtl=0x9 model=0x29 at cycle 36, pc=0x000000c0 ...
```

**Back to the reference blocks.** A setting stays in the build directory until `-U` removes it:

```sh
igny run cmake -S . -B "$BUILD" -UKALAM_RTL_SRC_alu_adder -UKALAM_RTL_SRC_br_cmp
igny run cmake --build "$BUILD" -j8
```

## Debug with GDB

Build the counters demo with symbols, run it in one terminal, and attach GDB from a second one
(set up as in "In every new shell"):

```sh
igny run make -C fw BUILD="$BUILD/fw-debug" EXTRA_CFLAGS="-g -Og" DEMOS=counters
igny run vp/kalam_vp.py run "$BUILD/fw-debug/counters.elf" --preset lt --build "$BUILD" --gdb --gdb-port 3333
```

```sh
igny run riscv-none-elf-gdb "$BUILD/fw-debug/counters.elf" -ex "target remote 127.0.0.1:3333"
```

In GDB: `break main`, `continue`, `next`, `info registers`, then `detach`. The first terminal then
prints the result line.
