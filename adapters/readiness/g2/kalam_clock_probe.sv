// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : kalam_clock_probe.sv
// Created     : 2026-11-13
// Description : Tool-readiness RTL fixture on the shared clock.
// =============================================================================
// Tool-readiness fixture only; this is not a Kalam IP or frozen student port.
module kalam_clock_probe (
    input  logic       clk_i,
    input  logic       rst_ni,
    input  logic       enable_i,
    output logic [7:0] value_o
);
    always_ff @(posedge clk_i) begin
        if (!rst_ni) begin
            value_o <= 8'b0;
        end else if (enable_i) begin
            value_o <= value_o + 8'd1;
        end
    end
endmodule
