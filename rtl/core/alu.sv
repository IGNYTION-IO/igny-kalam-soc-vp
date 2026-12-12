// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// alu.sv - B6 ALU: the 10 RV32I operations, built from its four sub-blocks (CORE-03 to CORE-05).
// Inputs arrive after the alu_src_a / alu_src_b multiplexers; the operation comes from B3. Combinational.
module alu
  import rv32i_pkg::alu_op_e, rv32i_pkg::ALU_ADD, rv32i_pkg::ALU_SUB, rv32i_pkg::ALU_SLL, rv32i_pkg::ALU_SLT,
         rv32i_pkg::ALU_SLTU, rv32i_pkg::ALU_XOR, rv32i_pkg::ALU_SRL, rv32i_pkg::ALU_SRA, rv32i_pkg::ALU_OR,
         rv32i_pkg::ALU_AND;
(
    input  logic [31:0] a_i,
    input  logic [31:0] b_i,
    input  alu_op_e     op_i,
    output logic [31:0] res_o
);
  logic [31:0] sum, shifted, logic_res;
  logic        lt;
  logic [1:0]  logic_op;

  alu_adder   u_adder   (.a_i(a_i), .b_i(b_i), .sub_i(op_i == ALU_SUB), .sum_o(sum));
  alu_shifter u_shifter (.a_i(a_i), .shamt_i(b_i[4:0]), .dir_i(op_i == ALU_SRL || op_i == ALU_SRA),
                         .arith_i(op_i == ALU_SRA), .res_o(shifted));
  alu_slt     u_slt     (.a_i(a_i), .b_i(b_i), .unsigned_i(op_i == ALU_SLTU), .lt_o(lt));
  alu_logic   u_logic   (.a_i(a_i), .b_i(b_i), .op_i(logic_op), .res_o(logic_res));

  always_comb begin
    unique case (op_i)
      ALU_OR:  logic_op = 2'd1;
      ALU_AND: logic_op = 2'd2;
      default: logic_op = 2'd0;      // XOR
    endcase
    unique case (op_i)
      ALU_ADD, ALU_SUB:           res_o = sum;
      ALU_SLL, ALU_SRL, ALU_SRA:  res_o = shifted;
      ALU_SLT, ALU_SLTU:          res_o = {31'd0, lt};
      ALU_XOR, ALU_OR, ALU_AND:   res_o = logic_res;
      default:                    res_o = 32'd0;
    endcase
  end
endmodule
