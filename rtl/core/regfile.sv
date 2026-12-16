// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// regfile.sv - B5 register file: 31 x 32-bit registers, x0 hardwired to zero (CORE-02).
// Two combinational read ports and one write port, written on the rising clock edge. A write to x0 is
// dropped. rst_n = 0 at a rising edge clears every register (the core's reset: rst_n or boot_hold).
module regfile (
    input  logic        clk,
    input  logic        rst_n,
    input  logic [4:0]  rs1_i,
    input  logic [4:0]  rs2_i,
    output logic [31:0] rs1_data_o,
    output logic [31:0] rs2_data_o,
    input  logic        we_i,
    input  logic [4:0]  rd_i,
    input  logic [31:0] rd_data_i
);
  logic [31:0] x_q [1:31];

  always_ff @(posedge clk) begin
    if (!rst_n) begin
      for (int i = 1; i < 32; i++) x_q[i] <= 32'd0;
    end else if (we_i && rd_i != 5'd0) begin
      x_q[rd_i] <= rd_data_i;
    end
  end

  assign rs1_data_o = (rs1_i == 5'd0) ? 32'd0 : x_q[rs1_i];
  assign rs2_data_o = (rs2_i == 5'd0) ? 32'd0 : x_q[rs2_i];
endmodule
