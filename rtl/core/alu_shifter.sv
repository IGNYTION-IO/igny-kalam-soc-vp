// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// alu_shifter.sv - B6 sub-block: barrel shifter for SLL, SRL, SRA (and the immediate forms).
// Only shamt_i[4:0] is used (CORE-05: shift amounts are the low 5 bits). Combinational.
module alu_shifter (
    input  logic [31:0] a_i,
    input  logic [4:0]  shamt_i,
    input  logic        dir_i,     // 0 = left, 1 = right
    input  logic        arith_i,   // with dir_i = 1: 1 = arithmetic (copy the sign bit), 0 = logical
    output logic [31:0] res_o
);
  always_comb begin
    if (!dir_i)       res_o = a_i << shamt_i;
    else if (arith_i) res_o = 32'($signed(a_i) >>> shamt_i);
    else              res_o = a_i >> shamt_i;
  end
endmodule
