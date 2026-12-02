// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : description.hpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol description component.
// =============================================================================
#pragma once
#include "riscv/debug/target.hpp"
namespace test {
inline riscv::debug::description describe(unsigned count=32, unsigned xlen=32, unsigned fp=0) {
    using namespace riscv::debug;
    hart_desc hart{1,xlen,count,count==16?base_isa::e:base_isa::i,{}, {}};
    for(unsigned i=0;i<count;++i) hart.registers.push_back({i,i,xlen,reg_kind::gpr,"x"+std::to_string(i),"org.gnu.gdb.riscv.cpu",i!=0});
    hart.registers.push_back({32,0,xlen,reg_kind::pc,"pc","org.gnu.gdb.riscv.cpu",true});
    if(fp) {
        hart.extensions={"F"}; if(fp==64) hart.extensions.push_back("D");
        for(unsigned i=0;i<32;++i) hart.registers.push_back({33+i,i,fp,reg_kind::fpr,"f"+std::to_string(i),"org.gnu.gdb.riscv.fpu",true});
        for(unsigned i=1;i<=3;++i) hart.registers.push_back({64+i,i,32,reg_kind::csr,i==1?"fflags":i==2?"frm":"fcsr","org.gnu.gdb.riscv.fpu",true});
    }
    return {{hart},{{0,0x100,region_kind::rom,true,false,true},{0x100,0x100,region_kind::ram,true,true,false},{0x480,0x10,region_kind::ram,false,false,false}}, {true,true,true,true,true,64}, {"state","stats","last-refusal"}};
}
}
