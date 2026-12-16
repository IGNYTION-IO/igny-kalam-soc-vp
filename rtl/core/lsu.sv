// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// lsu.sv - B8 load-store unit, the only KSB master (CORE-07, CORE-09, CORE-11, KSB-01 to KSB-04).
//
// Stores: the data goes on its byte lanes with matching byte enables. Loads: the word is read with all byte
// enables set, then the addressed byte or halfword is extracted and sign- or zero-extended. A halfword or word
// access that is not naturally aligned sets misaligned_o and makes no bus access (the core halts). With
// active_i = 0 (held, halted, or an illegal or halting instruction) the bus is idle. Combinational.
module lsu
  import rv32i_pkg::ctrl_t, rv32i_pkg::MEM_BYTE, rv32i_pkg::MEM_HALF, rv32i_pkg::MEM_WORD;
(
    input  ctrl_t       ctrl_i,
    input  logic [31:0] addr_i,          // ALU result: rs1 + imm
    input  logic [31:0] store_data_i,    // rs2
    input  logic        active_i,
    output logic        ksb_re,
    output logic        ksb_we,
    output logic [31:0] ksb_addr,
    output logic [3:0]  ksb_be,
    output logic [31:0] ksb_wdata,
    input  logic [31:0] ksb_rdata,
    output logic [31:0] load_data_o,
    output logic        misaligned_o
);
  wire [1:0] ofs = addr_i[1:0];
  wire [4:0] sh  = {ofs, 3'b000};
  logic [31:0] w;

  always_comb begin
    misaligned_o = (ctrl_i.mem_re || ctrl_i.mem_we) &&
                   ((ctrl_i.mem_size == MEM_HALF && ofs[0]) || (ctrl_i.mem_size == MEM_WORD && ofs != 2'b00));
    ksb_re    = active_i && ctrl_i.mem_re && !misaligned_o;
    ksb_we    = active_i && ctrl_i.mem_we && !misaligned_o;
    ksb_addr  = {addr_i[31:2], 2'b00};
    ksb_be    = 4'b0000;
    ksb_wdata = 32'd0;
    if (ksb_re) ksb_be = 4'b1111;
    if (ksb_we) begin
      unique case (ctrl_i.mem_size)
        MEM_BYTE: begin ksb_be = 4'b0001 << ofs; ksb_wdata = {24'd0, store_data_i[7:0]}  << sh; end
        MEM_HALF: begin ksb_be = 4'b0011 << ofs; ksb_wdata = {16'd0, store_data_i[15:0]} << sh; end
        default:  begin ksb_be = 4'b1111;        ksb_wdata = store_data_i; end
      endcase
    end
    w = ksb_rdata >> sh;
    unique case (ctrl_i.mem_size)
      MEM_BYTE: load_data_o = ctrl_i.mem_unsigned ? {24'd0, w[7:0]}  : {{24{w[7]}},  w[7:0]};
      MEM_HALF: load_data_o = ctrl_i.mem_unsigned ? {16'd0, w[15:0]} : {{16{w[15]}}, w[15:0]};
      default:  load_data_o = ksb_rdata;
    endcase
  end

  logic _unused;
  assign _unused = &{1'b0, ctrl_i, w[31:16]};
endmodule
