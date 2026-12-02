// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : schema_test.cpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol schema test component.
// =============================================================================
#include "riscv/debug/schema.hpp"
#include "description.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace riscv::debug;
void check(bool b,const char* m) { if(!b) throw std::runtime_error(m); }
template<class F> void rejects(F change) {
    auto d=test::describe(); change(d); bool rejected=false;
    try { schema s(std::move(d)); } catch(const std::invalid_argument&) { rejected=true; }
    check(rejected,"invalid description accepted");
}
int main() {
    try {
        for(unsigned n:{16u,32u}) for(unsigned width:{32u,64u}) {
            auto d=test::describe(n,width); std::reverse(d.harts[0].registers.begin(),d.harts[0].registers.end());
            schema s(d); check(s.register_bytes()==(n+1)*width/8,"descriptor must size g packet");
            check(s.find_register(32) && s.find_register(32)->kind==reg_kind::pc,"explicit PC regnum");
            check(s.has_hart(1) && !s.has_hart(0),"valid hart IDs");
            check((s.find_register(16)!=nullptr)==(n==32),"E has no x16 padding");
            auto xml=s.target_xml(); check(xml.find("riscv:rv"+std::to_string(width))!=std::string::npos,"XLEN XML");
            check(xml.find("regnum=\"32\"")!=std::string::npos,"PC XML");
            check(s.memory_xml().find("type=\"rom\"")!=std::string::npos && s.memory_xml().find("0x480")!=std::string::npos,"complete memory map");
        }
        for(unsigned fp:{32u,64u}) { schema s(test::describe(32,64,fp)); check(s.target_xml().find("fcsr")!=std::string::npos,"FP schema"); }
        auto csr=test::describe(); csr.harts[0].registers.push_back({100,0x300,32,reg_kind::csr,"mstatus","org.gnu.gdb.riscv.csr",true});
        check(schema(csr).register_bytes()==136,"CSR included once");
        rejects([](auto& d){d.harts.clear();});
        rejects([](auto& d){d.harts[0].id=0;});
        rejects([](auto& d){d.harts[0].xlen=128;});
        rejects([](auto& d){d.harts[0].base=base_isa::e;});
        rejects([](auto& d){d.harts[0].registers[0].writable=true;});
        rejects([](auto& d){d.harts[0].extensions={"C"};});
        rejects([](auto& d){d.harts[0].registers.pop_back();});
        rejects([](auto& d){d.harts[0].registers[1].number=0;});
        rejects([](auto& d){d.harts[0].registers[1].name="x0";});
        rejects([](auto& d){d.harts[0].registers[1].bits=64;});
        rejects([](auto& d){d.harts[0].registers.push_back({99,0,32,static_cast<reg_kind>(999),"bad","unknown",true});});
        rejects([](auto& d){d.harts[0].extensions={"D"};});
        rejects([](auto& d){d.memory.push_back({0xff,4,region_kind::ram,true,true,false});});
        rejects([](auto& d){d.memory[0].length=0;});
        rejects([](auto& d){d.memory[0].address=UINT64_MAX;});
        rejects([](auto& d){d.memory[0].kind=static_cast<region_kind>(999);});
        rejects([](auto& d){auto h=d.harts[0];h.id=2;h.registers[0].name="zero";d.harts.push_back(h);});
        rejects([](auto& d){d.readonly_monitor_prefixes={"state;rm"};});
        std::cout<<"SCHEMA_PASS\n";
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
