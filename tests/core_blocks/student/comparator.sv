// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : comparator.sv
// Created     : 2026-12-03
// Description : A Week 1 style comparator for the core-block acceptance harness.
// =============================================================================
// A W-bit comparator with the Week 1 ports (a, b, is_signed, lt, eq, gt), written as a student
// would: subtract and read the sign, flipping the top bits for a signed compare. The week1 br_cmp
// wrapper instantiates it with W = 32.
module comparator #(
    parameter int W = 8
) (
    input  logic [W-1:0] a,
    input  logic [W-1:0] b,
    input  logic         is_signed,
    output logic         lt,
    output logic         eq,
    output logic         gt
);
  // Flipping the sign bits maps signed order onto unsigned order.
  logic [W-1:0] a_u, b_u;
  logic [W:0]   diff;
  assign a_u  = {a[W-1] ^ is_signed, a[W-2:0]};
  assign b_u  = {b[W-1] ^ is_signed, b[W-2:0]};
  assign diff = {1'b0, a_u} - {1'b0, b_u};
  assign lt   = diff[W];
  assign eq   = (a == b);
  assign gt   = !lt && !eq;
endmodule
