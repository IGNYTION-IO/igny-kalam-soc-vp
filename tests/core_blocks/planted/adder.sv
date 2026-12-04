// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : adder.sv
// Created     : 2026-12-03
// Description : Planted fault: the Week 1 adder loses the carry into bit 5.
// =============================================================================
// The student adder with one planted fault: the carry into bit 5 is dropped. Shadow must stop at
// the first instruction whose sum needs that carry and name alu_adder.sum_o.
module adder #(
    parameter int W = 8
) (
    input  logic [W-1:0] a,
    input  logic [W-1:0] b,
    input  logic         cin,
    output logic [W-1:0] sum,
    output logic         cout
);
  logic [W:0] carry;
  assign carry[0] = cin;
  for (genvar i = 0; i < W; i++) begin : g_bit
    logic c_in;
    assign c_in         = (i == 5) ? 1'b0 : carry[i];
    assign sum[i]       = a[i] ^ b[i] ^ c_in;
    assign carry[i + 1] = (a[i] & b[i]) | (c_in & (a[i] ^ b[i]));
  end
  assign cout = carry[W];
endmodule
