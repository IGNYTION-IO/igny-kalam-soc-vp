// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// imm_gen.sv - B4 immediate generator: the sign-extended immediate of each instruction format
// (RISC-V Unprivileged ISA, section 2.3). The format comes from B3. Combinational.
module imm_gen
  import rv32i_pkg::imm_type_e, rv32i_pkg::IMM_I, rv32i_pkg::IMM_S, rv32i_pkg::IMM_B, rv32i_pkg::IMM_U,
         rv32i_pkg::IMM_J;
(
    input  logic [31:0] insn_i,
    input  imm_type_e   imm_type_i,
    output logic [31:0] imm_o
);
  always_comb begin
    unique case (imm_type_i)
      IMM_I:   imm_o = {{21{insn_i[31]}}, insn_i[30:20]};
      IMM_S:   imm_o = {{21{insn_i[31]}}, insn_i[30:25], insn_i[11:7]};
      IMM_B:   imm_o = {{20{insn_i[31]}}, insn_i[7], insn_i[30:25], insn_i[11:8], 1'b0};
      IMM_U:   imm_o = {insn_i[31:12], 12'd0};
      IMM_J:   imm_o = {{12{insn_i[31]}}, insn_i[19:12], insn_i[20], insn_i[30:21], 1'b0};
      default: imm_o = 32'd0;
    endcase
  end

  logic _unused;
  assign _unused = &{1'b0, insn_i[6:0]};   // the opcode is B3's business
endmodule
