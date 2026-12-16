// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// decoder.sv - B3 decoder and control: turns one instruction into the control word ctrl_t
// (Arch-VP section 3 table) and the register indices. Combinational.
//
// Legal encodings (CORE-03, CORE-08, CORE-09, CORE-12): the 37 RV32I instructions other than ECALL/EBREAK,
// FENCE with funct3 = 000, and the exact ECALL and EBREAK words (halt_req = 1). Anything else sets illegal = 1
// and clears every other field, so no register, memory or PC change can follow from it.
module decoder
  import rv32i_pkg::*;
(
    input  logic [31:0] insn_i,
    output ctrl_t       ctrl_o,
    output logic [4:0]  rs1_o,
    output logic [4:0]  rs2_o,
    output logic [4:0]  rd_o
);
  wire [6:0] op = insn_i[6:0];
  wire [2:0] f3 = insn_i[14:12];
  wire [6:0] f7 = insn_i[31:25];

  assign rs1_o = insn_i[19:15];
  assign rs2_o = insn_i[24:20];
  assign rd_o  = insn_i[11:7];

  ctrl_t c;
  logic  bad;

  always_comb begin
    c   = '0;            // every field 0: SRC_A_RS1, SRC_B_RS2, ALU_ADD, IMM_I, WB_ALU, MEM_BYTE, BR_EQ
    bad = 1'b0;
    unique case (op)
      OP_LUI:   begin c.reg_we = 1'b1; c.alu_src_a = SRC_A_ZERO; c.alu_src_b = SRC_B_IMM; c.imm_type = IMM_U; end
      OP_AUIPC: begin c.reg_we = 1'b1; c.alu_src_a = SRC_A_PC;   c.alu_src_b = SRC_B_IMM; c.imm_type = IMM_U; end
      OP_JAL:   begin c.reg_we = 1'b1; c.wb_sel = WB_PC4; c.jal = 1'b1; c.imm_type = IMM_J; end
      OP_JALR:
        if (f3 != 3'd0) bad = 1'b1;
        else begin c.reg_we = 1'b1; c.wb_sel = WB_PC4; c.jalr = 1'b1; c.alu_src_b = SRC_B_IMM; end
      OP_BRANCH:
        if (f3 == 3'd2 || f3 == 3'd3) bad = 1'b1;
        else begin c.branch = 1'b1; c.br_op = br_op_e'(f3); c.imm_type = IMM_B; end
      OP_LOAD:
        if (f3 == 3'd3 || f3 == 3'd6 || f3 == 3'd7) bad = 1'b1;
        else begin
          c.reg_we = 1'b1; c.mem_re = 1'b1; c.wb_sel = WB_MEM; c.alu_src_b = SRC_B_IMM;
          c.mem_size = mem_size_e'(f3[1:0]); c.mem_unsigned = f3[2];
        end
      OP_STORE:
        if (f3 > 3'd2) bad = 1'b1;
        else begin
          c.mem_we = 1'b1; c.alu_src_b = SRC_B_IMM; c.imm_type = IMM_S; c.mem_size = mem_size_e'(f3[1:0]);
        end
      OP_IMM: begin
        c.reg_we = 1'b1; c.alu_src_b = SRC_B_IMM;
        unique case (f3)
          3'd0: c.alu_op = ALU_ADD;
          3'd2: c.alu_op = ALU_SLT;
          3'd3: c.alu_op = ALU_SLTU;
          3'd4: c.alu_op = ALU_XOR;
          3'd6: c.alu_op = ALU_OR;
          3'd7: c.alu_op = ALU_AND;
          3'd1: if (f7 == 7'h00) c.alu_op = ALU_SLL; else bad = 1'b1;
          3'd5: if (f7 == 7'h00) c.alu_op = ALU_SRL; else if (f7 == 7'h20) c.alu_op = ALU_SRA; else bad = 1'b1;
          default: ;
        endcase
      end
      OP_OP:
        if ((f7 != 7'h00 && f7 != 7'h20) || (f7 == 7'h20 && f3 != 3'd0 && f3 != 3'd5)) bad = 1'b1;
        else begin
          c.reg_we = 1'b1;
          unique case (f3)
            3'd0: c.alu_op = (f7 == 7'h20) ? ALU_SUB : ALU_ADD;
            3'd1: c.alu_op = ALU_SLL;
            3'd2: c.alu_op = ALU_SLT;
            3'd3: c.alu_op = ALU_SLTU;
            3'd4: c.alu_op = ALU_XOR;
            3'd5: c.alu_op = (f7 == 7'h20) ? ALU_SRA : ALU_SRL;
            3'd6: c.alu_op = ALU_OR;
            3'd7: c.alu_op = ALU_AND;
            default: ;
          endcase
        end
      OP_FENCE:  if (f3 != 3'd0) bad = 1'b1;           // FENCE is a no-op (CORE-12)
      OP_SYSTEM: if (insn_i == INSN_ECALL || insn_i == INSN_EBREAK) c.halt_req = 1'b1; else bad = 1'b1;
      default:   bad = 1'b1;
    endcase
    if (bad) begin
      c = '0;
      c.illegal = 1'b1;
    end
    ctrl_o = c;
  end
endmodule
