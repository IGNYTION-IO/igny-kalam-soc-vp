// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : probe_student.sv
// Created     : 2026-11-27
// Description : Wrapper test fixture: student view with different behaviour.
// =============================================================================
// Same private interface, deliberately different behavior to prove selection.
module probe_student (
    input logic clk_i,
    input logic rst_ni,
    input logic enable_i,
    input logic [7:0] step_i,
    output logic [7:0] value_o,
    output logic [63:0] echo_o
);
    always_ff @(posedge clk_i) begin
        if (!rst_ni) value_o <= 8'h00;
        else if (enable_i) value_o <= value_o + step_i + 8'h01;
    end
    assign echo_o = {8{step_i}};
endmodule
