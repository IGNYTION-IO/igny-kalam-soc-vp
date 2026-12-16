// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : alu_logic.sv
// Created     : 2026-12-04
// Description : Planted fault: the ALU's logic sub-block loses bit 4 of an XOR.
// =============================================================================
// A student's logic sub-block for the B6 ALU with one planted fault: bit 4 of an XOR result is
// always 0. Built into the reference ALU in place of its own logic sub-block, shadow must stop at
// the first XOR whose result has bit 4 set and name alu.res_o.
module alu_logic (
    input  logic [31:0] a_i,
    input  logic [31:0] b_i,
    input  logic [1:0]  op_i,   // 0 = XOR, 1 = OR, 2 = AND, 3 = 0
    output logic [31:0] res_o
);
  always_comb begin
    unique case (op_i)
      2'd0:    res_o = (a_i ^ b_i) & ~32'h0000_0010;   // the planted fault
      2'd1:    res_o = a_i | b_i;
      2'd2:    res_o = a_i & b_i;
      default: res_o = '0;
    endcase
  end
endmodule
