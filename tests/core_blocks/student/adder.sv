// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : adder.sv
// Created     : 2026-12-03
// Description : A Week 1 style ripple-carry adder for the core-block acceptance harness.
// =============================================================================
// A W-bit ripple-carry adder with the Week 1 ports (a, b, cin, sum, cout), written as a student
// would: one full adder per bit. The week1 alu_adder wrapper instantiates it with W = 32.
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
    assign sum[i]       = a[i] ^ b[i] ^ carry[i];
    assign carry[i + 1] = (a[i] & b[i]) | (carry[i] & (a[i] ^ b[i]));
  end
  assign cout = carry[W];
endmodule
