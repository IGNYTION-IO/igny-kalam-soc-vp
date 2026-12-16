// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : imm_gen.sv
// Created     : 2026-12-04
// Description : Planted fault: the immediate generator does not sign-extend I-type immediates.
// =============================================================================
// A student's B4 immediate generator with one planted fault: an I-type immediate is zero-extended
// instead of sign-extended. Shadow must stop at the first instruction with a negative I-type
// immediate and name imm_gen.imm_o.
module imm_gen
  import rv32i_pkg::imm_type_e, rv32i_pkg::IMM_I, rv32i_pkg::IMM_S, rv32i_pkg::IMM_B,
         rv32i_pkg::IMM_U, rv32i_pkg::IMM_J;
(
    input  logic [31:0] insn_i,
    input  imm_type_e   imm_type_i,
    output logic [31:0] imm_o
);
  always_comb begin
    unique case (imm_type_i)
      IMM_I:   imm_o = {20'b0, insn_i[31:20]};   // the planted fault: no sign extension
      IMM_S:   imm_o = {{20{insn_i[31]}}, insn_i[31:25], insn_i[11:7]};
      IMM_B:   imm_o = {{19{insn_i[31]}}, insn_i[31], insn_i[7], insn_i[30:25], insn_i[11:8], 1'b0};
      IMM_U:   imm_o = {insn_i[31:12], 12'b0};
      IMM_J:   imm_o = {{11{insn_i[31]}}, insn_i[31], insn_i[19:12], insn_i[20], insn_i[30:21],
                        1'b0};
      default: imm_o = '0;
    endcase
  end

  logic _unused;   // the opcode bits select no immediate field
  assign _unused = &{1'b0, insn_i[6:0]};
endmodule
