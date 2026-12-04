// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// rv32i_pkg.sv - shared types for the Eklavya-RV32I core and the KSB (Arch-VP section 3, Spec sections 4-5).
//
// Frozen at the Week 4 spec gate. Every core block (B1-B8) and every KSB slave (B9-B11, P1-P5) imports this
// package; no block defines its own copy of these types. Change it only through a spec ECO.
package rv32i_pkg;

  // ---------------------------------------------------------------------------------------------
  // RV32I base opcodes (instruction bits [6:0]), RISC-V Unprivileged ISA chapter 2
  // ---------------------------------------------------------------------------------------------
  localparam logic [6:0] OP_LUI    = 7'b0110111;
  localparam logic [6:0] OP_AUIPC  = 7'b0010111;
  localparam logic [6:0] OP_JAL    = 7'b1101111;
  localparam logic [6:0] OP_JALR   = 7'b1100111;
  localparam logic [6:0] OP_BRANCH = 7'b1100011;
  localparam logic [6:0] OP_LOAD   = 7'b0000011;
  localparam logic [6:0] OP_STORE  = 7'b0100011;
  localparam logic [6:0] OP_IMM    = 7'b0010011;
  localparam logic [6:0] OP_OP     = 7'b0110011;
  localparam logic [6:0] OP_FENCE  = 7'b0001111;   // MISC-MEM; only funct3 = 000 is legal (CORE-12)
  localparam logic [6:0] OP_SYSTEM = 7'b1110011;   // only exact ECALL / EBREAK encodings (CORE-09)

  localparam logic [31:0] INSN_ECALL  = 32'h0000_0073;
  localparam logic [31:0] INSN_EBREAK = 32'h0010_0073;

  // ---------------------------------------------------------------------------------------------
  // Control signals produced by B3 (decoder and control) - Arch-VP section 3 table
  // ---------------------------------------------------------------------------------------------
  typedef enum logic [1:0] { SRC_A_RS1 = 2'd0, SRC_A_PC = 2'd1, SRC_A_ZERO = 2'd2 } alu_src_a_e;
  typedef enum logic       { SRC_B_RS2 = 1'b0, SRC_B_IMM = 1'b1 } alu_src_b_e;

  typedef enum logic [3:0] {
    ALU_ADD  = 4'd0, ALU_SUB  = 4'd1, ALU_SLL = 4'd2, ALU_SLT = 4'd3, ALU_SLTU = 4'd4,
    ALU_XOR  = 4'd5, ALU_SRL  = 4'd6, ALU_SRA = 4'd7, ALU_OR  = 4'd8, ALU_AND  = 4'd9
  } alu_op_e;

  typedef enum logic [2:0] { IMM_I = 3'd0, IMM_S = 3'd1, IMM_B = 3'd2, IMM_U = 3'd3, IMM_J = 3'd4 } imm_type_e;
  typedef enum logic [1:0] { WB_ALU = 2'd0, WB_MEM = 2'd1, WB_PC4 = 2'd2 } wb_sel_e;
  typedef enum logic [1:0] { MEM_BYTE = 2'd0, MEM_HALF = 2'd1, MEM_WORD = 2'd2 } mem_size_e;

  typedef enum logic [2:0] {
    BR_EQ = 3'd0, BR_NE = 3'd1, BR_LT = 3'd4, BR_GE = 3'd5, BR_LTU = 3'd6, BR_GEU = 3'd7
  } br_op_e;                                       // encodings equal funct3 of the branch instructions

  // Everything B3 tells the rest of the core about one instruction.
  typedef struct packed {
    logic        reg_we;        // 1 = write rd (writes to x0 are dropped by B5, CORE-02)
    alu_src_a_e  alu_src_a;     // RS1, PC (AUIPC) or ZERO (LUI)
    alu_src_b_e  alu_src_b;     // RS2 or the immediate
    alu_op_e     alu_op;
    imm_type_e   imm_type;
    wb_sel_e     wb_sel;        // ALU result, load data, or pc + 4 (JAL, JALR)
    logic        mem_re;        // load
    logic        mem_we;        // store
    mem_size_e   mem_size;
    logic        mem_unsigned;  // 1 for LBU, LHU
    logic        branch;        // conditional branch
    br_op_e      br_op;
    logic        jal;
    logic        jalr;
    logic        illegal;       // not one of the 37 legal encodings or FENCE (CORE-12)
    logic        halt_req;      // ECALL or EBREAK (CORE-09)
  } ctrl_t;

  // ---------------------------------------------------------------------------------------------
  // KSB (Spec section 5, Arch-VP section 7.2)
  // ---------------------------------------------------------------------------------------------
  // The load-store unit (B8) is the only master. One access per clock: the request is valid for the
  // whole cycle, read data is combinational, and writes and read side effects take effect at the
  // rising edge that ends the cycle.
  typedef struct packed {
    logic        re;            // load this cycle
    logic        we;            // store this cycle
    logic [31:0] addr;          // byte address; addr[1:0] = 0 (B8 aligns)
    logic [3:0]  be;            // byte enables for stores
    logic [31:0] wdata;         // store data already on its byte lanes
  } ksb_req_t;

  // One-hot slave selects from B10 (addr_dec), in this order.
  typedef enum int unsigned {
    KSB_S_DMEM = 0, KSB_S_GPIO = 1, KSB_S_CNT = 2, KSB_S_SPIM = 3, KSB_S_SPIS = 4,
    KSB_S_I2CM = 5, KSB_S_I2CS = 6, KSB_S_SIM = 7
  } ksb_slave_e;
  localparam int unsigned KSB_NSLAVES = 8;

endpackage
