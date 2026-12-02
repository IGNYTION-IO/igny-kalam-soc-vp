// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : kalam_bus_probe.sv
// Created     : 2026-11-13
// Description : Tool-boundary RTL fixture for the RTL-to-TLM return path.
// =============================================================================
// Private tool-boundary fixture, not a student or Kalam-SoC module contract.
module kalam_bus_probe (
    input  logic        clk_i,
    input  logic        rst_ni,
    input  logic [31:0] base_i,
    input  logic [31:0] rdata_i,
    output logic [31:0] address_o,
    output logic        read_o,
    output logic [31:0] captured_address_o,
    output logic [31:0] captured_data_o,
    output logic        captured_valid_o
);
    logic [31:0] address_q;
    assign address_o = address_q;
    assign read_o = rst_ni;
    always_ff @(posedge clk_i) begin
        if (!rst_ni) begin
            address_q <= base_i;
            captured_address_o <= 32'b0;
            captured_data_o <= 32'b0;
            captured_valid_o <= 1'b0;
        end else begin
            captured_address_o <= address_q;
            captured_data_o <= rdata_i;
            captured_valid_o <= 1'b1;
            address_q <= address_q + 32'd4;
        end
    end
endmodule
