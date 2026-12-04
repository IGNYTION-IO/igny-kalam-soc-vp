// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// br_cmp.sv - B7 branch comparator: decides whether a conditional branch is taken (CORE-03, CORE-05).
// op_i uses the branch funct3 encodings (rv32i_pkg::br_op_e). B1 uses taken_o only when ctrl.branch = 1.
// Combinational.
module br_cmp
  import rv32i_pkg::br_op_e, rv32i_pkg::BR_EQ, rv32i_pkg::BR_NE, rv32i_pkg::BR_LT, rv32i_pkg::BR_GE,
         rv32i_pkg::BR_LTU, rv32i_pkg::BR_GEU;
(
    input  logic [31:0] a_i,       // rs1
    input  logic [31:0] b_i,       // rs2
    input  br_op_e      op_i,
    output logic        taken_o
);
  always_comb begin
    unique case (op_i)
      BR_EQ:   taken_o = (a_i == b_i);
      BR_NE:   taken_o = (a_i != b_i);
      BR_LT:   taken_o = ($signed(a_i) <  $signed(b_i));
      BR_GE:   taken_o = ($signed(a_i) >= $signed(b_i));
      BR_LTU:  taken_o = (a_i <  b_i);
      BR_GEU:  taken_o = (a_i >= b_i);
      default: taken_o = 1'b0;     // funct3 = 2, 3: B3 marks the instruction illegal
    endcase
  end
endmodule
