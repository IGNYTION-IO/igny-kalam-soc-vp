// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// Licensed under the Solderpad Hardware License v 2.1 (the "License"); you may not use this file except in
// compliance with the License, or, at your option, the Apache License version 2.0. You may obtain a copy of
// the License at https://solderpad.org/licenses/SHL-2.1/ (and see LICENSE in the kit root). Unless required by
// applicable law or agreed to in writing, any work distributed under the License is distributed on an "AS IS"
// BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// alu_slt.sv - B6 sub-block: set-less-than for SLT, SLTI (signed) and SLTU, SLTIU (unsigned). Combinational.
module alu_slt (
    input  logic [31:0] a_i,
    input  logic [31:0] b_i,
    input  logic        unsigned_i,  // 1 = compare as unsigned
    output logic        lt_o         // 1 = a_i < b_i
);
  assign lt_o = unsigned_i ? (a_i < b_i) : ($signed(a_i) < $signed(b_i));
endmodule
