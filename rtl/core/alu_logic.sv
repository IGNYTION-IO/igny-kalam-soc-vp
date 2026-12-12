// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// alu_logic.sv - B6 sub-block: bitwise XOR, OR, AND. Combinational.
module alu_logic (
    input  logic [31:0] a_i,
    input  logic [31:0] b_i,
    input  logic [1:0]  op_i,      // 0 = XOR, 1 = OR, 2 = AND, 3 = result 0
    output logic [31:0] res_o
);
  always_comb begin
    unique case (op_i)
      2'd0:    res_o = a_i ^ b_i;
      2'd1:    res_o = a_i | b_i;
      2'd2:    res_o = a_i & b_i;
      default: res_o = 32'd0;
    endcase
  end
endmodule
