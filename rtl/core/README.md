# Kalam-SoC core RTL

The B6 `alu` and its four sub-blocks, B4 `imm_gen`, B7 `br_cmp`, both `week1/` wrappers and
[`rv32i_pkg.sv`](../pkg/rv32i_pkg.sv) come from `rtl_ref/` in the
Kalam-SoC SystemC VP Kit v1.3.0. They retain the original copyright and
licence notices (Apache-2.0 WITH SHL-2.1, with the Apache-2.0 option).

The product build uses the reference blocks by default. To supply a replacement,
set `KALAM_RTL_SRC_alu`, `KALAM_RTL_SRC_imm_gen`, `KALAM_RTL_SRC_alu_adder`
or `KALAM_RTL_SRC_br_cmp` at CMake configure
time. Each value is a semicolon-separated list of source paths, absolute or
relative to the product root, in compilation order. The build adds
`rv32i_pkg.sv`. A full replacement must retain the block name and ports.
For a Week 1 `adder` or `comparator`, list its source files and the matching
`rtl/core/week1/` wrapper. An empty value omits that block from the build.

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
