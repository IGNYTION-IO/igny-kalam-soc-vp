# Kalam-SoC core RTL

The B1 `pc_unit`, B5 `regfile`, B6 `alu` and its four sub-blocks, B4 `imm_gen`,
B7 `br_cmp`, both `week1/` wrappers and [`rv32i_pkg.sv`](../pkg/rv32i_pkg.sv)
come from `rtl_ref/` in the Kalam-SoC SystemC VP Kit v1.3.0. They retain the original copyright and
licence notices (Apache-2.0 WITH SHL-2.1, with the Apache-2.0 option).

`week1_split/alu_adder.sv` also comes from Dr. Kalam Silicon Forge, after that kit, with the same
notices. It builds the 32-bit add from two 16-bit Week 1 adders, so that a wrong carry out gives a
wrong sum. Use it in place of `week1/alu_adder.sv`; the [Week 1 lab](../../docs/WEEK1_LAB.md) shows
how. The check numbers in its header are those of DKSF's assembly test, `fw/tests/week1_arith.S`, not
those of the `week1_arith` demo here.

The product build uses the reference blocks by default. To supply a replacement,
set `KALAM_RTL_SRC_alu`, `KALAM_RTL_SRC_imm_gen`, `KALAM_RTL_SRC_alu_adder`,
`KALAM_RTL_SRC_br_cmp`, `KALAM_RTL_SRC_pc_unit` or `KALAM_RTL_SRC_regfile` at CMake configure
time. Each value is a semicolon-separated list of source paths, absolute or
relative to the product root, in compilation order. The build adds
`rv32i_pkg.sv`. A full replacement must retain the block name and ports.
For a Week 1 `adder` or `comparator`, list its source files and the matching
`rtl/core/week1/` wrapper, or `rtl/core/week1_split/` for the adder. An empty value omits that block from the build.

The standalone B3 `decoder` also comes from the kit's `rtl_ref/core/` with
its original copyright and licence notices. Set `KALAM_RTL_SRC_decoder` to
replace it. Use `kalam_rtl_decoder_lint` to lint it, build
`kalam_rtl_decoder_test`, then run `ctest -R '^rtl_decoder$'` in the build.

The standalone B8 `lsu` comes from the same kit directory. Use
`KALAM_RTL_SRC_lsu` to replace it, `kalam_rtl_lsu_lint` to lint it, and
`kalam_rtl_lsu_test` to build its port test. Run it with
`ctest -R '^rtl_lsu$'` in the build.

To replace a sub-block inside the full ALU, give `KALAM_RTL_SRC_alu` the top
module and all four sub-block sources, with your file replacing the reference
for that module. For example, add this argument to your normal configure command
to use the test fixture for the ALU's logic sub-block:

```sh
-DKALAM_RTL_SRC_alu='rtl/core/alu.sv;rtl/core/alu_adder.sv;rtl/core/alu_shifter.sv;tests/rtl/core_blocks/alu_logic.sv;rtl/core/alu_slt.sv'
```

The `KALAM_RTL_SRC_alu_adder` option controls the standalone adder. The full ALU
uses the adder source in its own list. Use `kalam_rtl_<block>_lint` to lint the
configured block. Warnings in block sources are fatal.

`pc_unit` and `regfile` are standalone clocked blocks. After configuring the
build, run their port tests with:

```sh
igny run cmake --build "$BUILD" --target kalam_rtl_pc_unit_test kalam_rtl_regfile_test
igny run ctest --test-dir "$BUILD" -R '^rtl_(pc_unit|regfile)$' --output-on-failure
```
