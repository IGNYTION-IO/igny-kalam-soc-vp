// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : probe_model.sv
// Created     : 2026-11-27
// Description : Wrapper test fixture: model view.
// =============================================================================
// Private wrapper fixture, not a Kalam block or a proposed student interface.
module probe_model (
    input logic clk_i,
    input logic rst_ni,
    input logic enable_i,
    input logic [7:0] step_i,
    output logic [7:0] value_o,
    output logic [63:0] echo_o
);
    always_ff @(posedge clk_i) begin
        if (!rst_ni) value_o <= 8'h00;
        else if (enable_i) value_o <= value_o + step_i;
    end
    assign echo_o = {8{step_i}};
endmodule
