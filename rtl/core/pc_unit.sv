// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// pc_unit.sv - B1 PC register and next-PC logic (CORE-01, CORE-06, CORE-09, CORE-10, CORE-11).
//
// pc_o is a flop. Each rising edge it takes the next PC: JAL pc + imm, JALR (rs1 + imm) with bit 0 cleared
// (the ALU computes rs1 + imm), a taken branch pc + imm, otherwise pc + 4. misaligned_o flags a jump or taken
// branch whose target is not 4-byte aligned; the core's halt logic then raises halt_i. With halt_i = 1 the PC
// stays where it is and halted_o sets, and it stays set (CORE-10) until the core is reset.
// core_hold_i = 1 (reset or boot_hold) keeps pc at 0 and clears halted_o.
module pc_unit
  import rv32i_pkg::ctrl_t;
(
    input  logic        clk,
    input  logic        rst_n,
    input  logic        core_hold_i,
    input  logic        halt_i,
    input  ctrl_t       ctrl_i,
    input  logic        br_taken_i,
    input  logic [31:0] imm_i,
    input  logic [31:0] alu_res_i,
    output logic [31:0] pc_o,
    output logic [31:0] pc4_o,
    output logic        halted_o,
    output logic        misaligned_o
);
  logic [31:0] pc_q, next_pc;
  logic        halted_q, redirect;

  assign pc4_o = pc_q + 32'd4;
  always_comb begin
    redirect = ctrl_i.jal || ctrl_i.jalr || (ctrl_i.branch && br_taken_i);
    if (ctrl_i.jalr)                              next_pc = {alu_res_i[31:1], 1'b0};
    else if (ctrl_i.jal || (ctrl_i.branch && br_taken_i)) next_pc = pc_q + imm_i;
    else                                          next_pc = pc4_o;
  end
  assign misaligned_o = redirect && (next_pc[1:0] != 2'b00);

  always_ff @(posedge clk) begin
    if (!rst_n || core_hold_i) begin
      pc_q     <= 32'd0;
      halted_q <= 1'b0;
    end else if (!halted_q) begin
      if (halt_i) halted_q <= 1'b1;
      else        pc_q     <= next_pc;
    end
  end

  assign pc_o     = pc_q;
  assign halted_o = halted_q;

  logic _unused;
  assign _unused = &{1'b0, ctrl_i, alu_res_i[0]};   // JALR clears bit 0 (CORE-06)
endmodule
