# Kalam-SoC core RTL

The B6 `alu_adder`, B7 `br_cmp`, both `week1/` wrappers and
[`rv32i_pkg.sv`](../pkg/rv32i_pkg.sv) come from `rtl_ref/` in the
Kalam-SoC SystemC VP Kit v1.3.0. They retain the original copyright and
licence notices (Apache-2.0 WITH SHL-2.1, with the Apache-2.0 option).

The product build uses the reference blocks by default. To supply a replacement,
set `KALAM_RTL_SRC_alu_adder` or `KALAM_RTL_SRC_br_cmp` at CMake configure
time. Each value is a semicolon-separated list of source paths, absolute or
relative to the product root, in compilation order. The build adds
`rv32i_pkg.sv`. A full replacement must retain the block name and ports.
For a Week 1 `adder` or `comparator`, list its source files and the matching
`rtl/core/week1/` wrapper. An empty value omits that block from the build.

Use `kalam_rtl_alu_adder_lint` or `kalam_rtl_br_cmp_lint` to lint a configured
block. Warnings in block sources are fatal.
