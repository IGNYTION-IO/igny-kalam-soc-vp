// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : comparator.sv
// Created     : 2026-12-03
// Description : Planted fault: the Week 1 comparator ignores is_signed.
// =============================================================================
// The student comparator with one planted fault: it always compares unsigned, so BLT and BGE go
// wrong when exactly one operand is negative. Shadow must stop at the first such branch and name
// br_cmp.taken_o.
module comparator #(
    parameter int W = 8
) (
    input  logic [W-1:0] a,
    input  logic [W-1:0] b,
    /* verilator lint_off UNUSEDSIGNAL */
    input  logic         is_signed,
    /* verilator lint_on UNUSEDSIGNAL */
    output logic         lt,
    output logic         eq,
    output logic         gt
);
  logic [W:0] diff;
  assign diff = {1'b0, a} - {1'b0, b};
  assign lt   = diff[W];
  assign eq   = (a == b);
  assign gt   = !lt && !eq;
endmodule
