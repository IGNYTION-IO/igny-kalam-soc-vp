// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : adder.sv
// Created     : 2026-12-03
// Description : Student adder fixture for the Week 1 wrapper.
// =============================================================================
module adder #(parameter int W = 32) (
    input  logic [W-1:0] a, b,
    input  logic cin,
    output logic [W-1:0] sum,
    output logic cout
);
  assign {cout, sum} = {1'b0, a} + {1'b0, b} + {{W{1'b0}}, cin};
endmodule
