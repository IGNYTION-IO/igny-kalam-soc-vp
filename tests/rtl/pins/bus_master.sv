// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : bus_master.sv
// Created     : 2026-11-27
// Description : RTL bus initiator fixture for the KSB pin adapter tests.
// =============================================================================
// Private rising-edge initiator with a pure instruction-fetch/decode chain.
// KSB pins follow Spec v1.2.1 section 5; the fetch/test ports are fixture-only.
module bus_master (
    input logic clk,
    input logic rst_n,
    input logic boot_hold,
    input logic halted_i,
    input logic [31:0] instruction_i,
    input logic [31:0] ksb_rdata,
    output logic [7:0] fetch_addr_o,
    output logic [31:0] ksb_addr,
    output logic ksb_re,
    output logic ksb_we,
    output logic [3:0] ksb_be,
    output logic [31:0] ksb_wdata,
    output logic [31:0] captured_o,
    output logic captured_valid_o
);
    always_ff @(posedge clk) begin
        if (!rst_n) begin
            fetch_addr_o <= 0;
            captured_o <= 0;
            captured_valid_o <= 0;
        end else if (!boot_hold && !halted_i) begin
            fetch_addr_o <= fetch_addr_o + 8'd1;
            captured_valid_o <= ksb_re;
            if (ksb_re) captured_o <= ksb_rdata;
        end else captured_valid_o <= 0;
    end
    assign ksb_addr = {24'b0, instruction_i[7:0]};
    assign ksb_wdata = {24'b0, instruction_i[23:16]};
    assign ksb_be = instruction_i[31:28];
    assign ksb_re = rst_n && !boot_hold && !halted_i && instruction_i[24];
    assign ksb_we = rst_n && !boot_hold && !halted_i && instruction_i[25];
    // Reserved instruction bits are not used by this private encoding.
    logic unused_encoding;
    assign unused_encoding = ^{instruction_i[27:26], instruction_i[15:8]};
endmodule
