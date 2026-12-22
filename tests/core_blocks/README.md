# Core-block acceptance

`acceptance.py` checks that the core-block views behave as they do in the Kalam-SoC SystemC VP Kit
v1.3.0: the Week 1 blocks `alu_adder` (the ALU's adder) and B7 `br_cmp`, the whole B6 `alu`, and
B4 `imm_gen`. For each program it runs dksf-vp through `vp/kalam_vp.py` at UT and
LT, and the kit's own VP on the same ELF, with the same views and the same RTL. It then compares:

- the result: PASS, FAIL, BUDGET (no `EXIT` within the cycle budget), SHADOW or HALT;
- for PASS and FAIL: the `EXIT` value, the console output and instret;
- for SHADOW: the block, port, RTL value, model value and pc of the first difference. The cycle is
  printed but not compared, because the two VPs count cycles from different points;
- for HALT: the pc and instret at the halt.

## What runs

| RTL source | Views | What it shows |
| --- | --- | --- |
| Reference blocks (`rtl/core/`: `alu_adder.sv`, `br_cmp.sv`, `alu.sv` with its sub-blocks, `imm_gen.sv`) | model; each block rtl, then shadow; `alu` and `alu_adder` together in each pair of rtl and shadow; all four rtl; all four shadow | The views agree with the model and with the kit, including how the ALU's view and its adder's view combine |
| Week 1 wrappers (`rtl/core/week1/`) around `student/adder.sv` and `student/comparator.sv` | each block rtl, then shadow; both rtl; both shadow | A student's Week 1 `adder` and `comparator` work in the chip |
| Week 1 wrappers around `planted/adder.sv` (the carry into bit 5 is lost) and `planted/comparator.sv` (always unsigned); the reference ALU with `planted/alu_logic.sv` as its logic sub-block (bit 4 of an XOR is lost); `planted/imm_gen.sv` (I-type immediates are not sign-extended) | each block rtl, then shadow | Shadow stops at the same instruction as the kit and names the block's output (`alu_adder.sum_o`, `br_cmp.taken_o`, `alu.res_o`, `imm_gen.imm_o`); rtl changes the program's result as it does in the kit |

The programs are the kit's `isa_selftest`, `counters_rules`, `counters`, `blink`, `halt_ecall`,
`halt_illegal` and `halt_misaligned`, built from the kit's `fw/` sources, and this repository's
`blink` and `counters`, built from `fw/`. All are built with riscv-none-elf-gcc 14.2.0 into the
scratch directory; no kit firmware enters the repository. The kit's other programs are not run.
Most need parts the platform does not have yet (the SPI and I2C blocks, the two-chip board). `echo`
needs the kit board's GPIO stimulus: the runner can drive the pins with `--press`, but this harness
does not use it. The harness lists each program with its reason as NOT RUN; none counts as a pass.

A run the kit ends in a CPU halt (CORE-09 to CORE-11) is compared by result, pc and instret. The
runner reports it as `HALT cause=<cause> pc=0x<8 hex> instret=N` with exit status 6; the cause is
printed, not compared, since the two VPs name causes differently. On a tree whose runner does not
report halts yet, such a run fails with "the session parked during a plain run"; the harness marks
that one failure BLOCKED.

The harness also checks that each planted fault is caught by shadow, naming its own block's output,
in at least one run.

## How to run it

It needs the kit unpacked (read only), the tools of [Getting started](../../docs/GETTING_STARTED.md)
(`igny run` puts the `kalam-vp` environment's riscv-none-elf-gcc and Verilator on `PATH`), and an
empty scratch directory:

```sh
igny run tests/core_blocks/acceptance.py --root . --kit <kit>/Kalam_SoC_SystemC_VP_v1.3.0 \
    --scratch <empty directory> \
    --cmake "$HOME/Crucible/tools/cmake/4.4.5/tool_bin/cmake" \
    --make "$HOME/Crucible/tools/make/4.4.1/tool_bin/make" \
    --systemc "$HOME/Crucible/tools/systemc/3.0.2/systemc" --cxx g++
```

`--presets ut` or `--presets lt` runs one level; `--only TEXT` runs the cases whose label contains
TEXT (the planted-fault summary is then skipped; a TEXT that matches no case compares nothing and
exits 2); `--max-cycles N` sets the budget of both VPs
(default 20000, above the longest program's 8069 cycles).

Every run must also report the row's level. The runner's result line ends with the preset it ran
and each component's level (`preset=lt (loosely timed) … components: soc.cpu0=lt …`). Both the
preset and the CPU, `soc.cpu0` exactly, must be the row's `ut` or `lt`. The result is the last
line the runner prints on stdout; any line before it is the firmware's console, even one that looks
like a result. The kit's output is read the same way. Both outputs are captured as bytes and the
consoles are compared byte for byte: only `\n` ends a line, so `X\r\n` and `X\n` differ, and a
console byte that is not text, such as `0xff`, is compared like any other. `report.json` shows such
bytes as `\xNN`. Every number in a result line (instret, cycles, the EXIT value, pc) must be a
whole field ending where the format's next word begins; `instret=14x` is not 14, and never agrees.
Each number must also fit the width of the variable that prints it: the counts of instructions,
steps and cycles are 64 bits in both VPs; the EXIT value is 32 bits in the kit and 64 bits in the
runner; pc and the instruction word are 32 bits; a shadow mismatch's values are 64 bits in the kit
and 32 bits in dksf-vp; a cycle budget is at most 2^63 − 1. This holds for every number on the
line, including those that are shown but not compared, such as the counts of steps and cycles. A
longer or larger value is refused before it is converted, and never agrees, even when both VPs
print the same one.
A refusal, or the runner's own error, comes on stderr instead.

Each case prints one line, `PASS`, `FAIL` or `BLOCKED`, with dksf-vp's result line; a case that
does not pass also prints the kit's result and the reason. The full results are written to
`report.json` in the scratch directory.

| Exit status | Meaning |
| --- | --- |
| 0 | Every case passed |
| 1 | A case failed |
| 2 | Nothing was compared: an input or tool is missing, a build failed, or `--only` matches no case |
| 3 | No case failed, but some are BLOCKED: the build does not have the RTL of a block the row runs as rtl or shadow (the runner's refusal on stderr, exit 2: `the platform did not admit the configuration: CPU block view requires RTL: soc.cpu0.core.<block>.view`), or the runner failed a halted run with "the session parked during a plain run" (exit 4) |
