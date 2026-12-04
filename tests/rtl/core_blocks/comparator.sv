// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : comparator.sv
// Created     : 2026-12-03
// Description : Student comparator fixture for the Week 1 wrapper.
// =============================================================================
module comparator #(parameter int W = 32) (
    input  logic [W-1:0] a, b,
    input  logic is_signed,
    output logic lt, eq, gt
);
  assign lt = is_signed ? ($signed(a) < $signed(b)) : (a < b);
  assign eq = a == b;
  assign gt = !lt && !eq;
endmodule
