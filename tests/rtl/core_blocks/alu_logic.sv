// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : alu_logic.sv
// Created     : 2026-12-04
// Description : Student logic fixture for the complete ALU.
// =============================================================================
module alu_logic (
    input  logic [31:0] a_i,
    input  logic [31:0] b_i,
    input  logic [1:0]  op_i,
    output logic [31:0] res_o
);
  logic [31:0] both, either;
  assign both = a_i & b_i;
  assign either = a_i | b_i;
  always_comb begin
    case (op_i)
      2'd0:    res_o = either & ~both;
      2'd1:    res_o = either;
      2'd2:    res_o = both;
      default: res_o = '0;
    endcase
  end
endmodule
