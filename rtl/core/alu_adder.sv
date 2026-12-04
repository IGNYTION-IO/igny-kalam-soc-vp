// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// alu_adder.sv - B6 sub-block: 32-bit adder/subtractor (Arch-VP section 2; docs/BLOCK_PORTS.md B6).
// sum_o = a_i + b_i when sub_i = 0, and a_i - b_i when sub_i = 1 (two's complement: a + ~b + 1).
// Used by ADD, SUB, ADDI, LUI, AUIPC, JALR and the load/store address. Combinational. Overflow is ignored (CORE-04).
module alu_adder (
    input  logic [31:0] a_i,
    input  logic [31:0] b_i,
    input  logic        sub_i,     // 1 = subtract
    output logic [31:0] sum_o
);
  assign sum_o = a_i + (b_i ^ {32{sub_i}}) + {31'd0, sub_i};
endmodule
