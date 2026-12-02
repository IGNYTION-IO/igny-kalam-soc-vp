// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : schema.cpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol schema component.
// =============================================================================
#include "riscv/debug/schema.hpp"
#include "riscv/debug/frame.hpp"
#include <algorithm>
#include <cctype>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
namespace riscv::debug {
namespace {
void require(bool b,const char* message) { if(!b) throw std::invalid_argument(message); }
bool identifier(const std::string& s) {
    return !s.empty() && s.size()<=96 && std::all_of(s.begin(),s.end(),[](unsigned char c){return std::isalnum(c)||c=='_'||c=='.';});
}
bool same(const hart_desc& a,const hart_desc& b) {
    if(a.xlen!=b.xlen || a.gpr_count!=b.gpr_count || a.base!=b.base || a.extensions!=b.extensions || a.registers.size()!=b.registers.size()) return false;
    for(std::size_t i=0;i<a.registers.size();++i) {
        const auto& x=a.registers[i];const auto& y=b.registers[i];
        if(x.number!=y.number || x.architectural_index!=y.architectural_index || x.bits!=y.bits || x.kind!=y.kind || x.name!=y.name || x.feature!=y.feature || x.writable!=y.writable) return false;
    }
    return true;
}
std::string hx(std::uint64_t n) {std::ostringstream s;s<<std::hex<<n;return s.str();}
}
schema::schema(description d): description_(std::move(d)) {
    auto& desc=description_;
    require(!desc.harts.empty() && desc.harts.size()<=32,"one to 32 harts required");
    std::set<hart_id> ids;
    for(auto& h:desc.harts) {
        require(h.id>0 && h.id<=UINT32_MAX && ids.insert(h.id).second,"invalid or duplicate hart ID");
        require(h.xlen==32 || h.xlen==64,"unsupported XLEN");
        require((h.base==base_isa::i && h.gpr_count==32)||(h.base==base_isa::e && h.gpr_count==16),"base/GPR mismatch");
        require(!h.registers.empty() && h.registers.size()<=256,"invalid register count");
        std::sort(h.extensions.begin(),h.extensions.end());
        const std::set<std::string> known={"M","A","F","D","Zicsr","Zifencei"};
        std::set<std::string> extensions;
        for(const auto& e:h.extensions) require(known.count(e) && extensions.insert(e).second,"unknown or duplicate extension");
        const bool f=extensions.count("F"), double_fp=extensions.count("D");
        require(!double_fp || f,"D requires F");
        std::set<std::uint32_t> numbers,gprs,fprs,csrs;
        std::set<std::string> names;
        unsigned pcs=0; std::size_t size=0;
        for(const auto& r:h.registers) {
            require(identifier(r.name) && identifier(r.feature),"invalid register identifier");
            require(numbers.insert(r.number).second && names.insert(r.name).second,"duplicate register");
            require(r.bits==32 || r.bits==64,"unsupported register width");
            size+=r.bits/8;
            switch(r.kind) {
            case reg_kind::gpr:
                require(r.architectural_index<h.gpr_count && gprs.insert(r.architectural_index).second && r.bits==h.xlen && r.feature=="org.gnu.gdb.riscv.cpu","invalid GPR");
                require(r.name=="x"+std::to_string(r.architectural_index),"GPR name must match its index");
                require(r.architectural_index!=0 || !r.writable,"x0 must be immutable");
                break;
            case reg_kind::pc:
                require(++pcs==1 && r.name=="pc" && r.bits==h.xlen && r.feature=="org.gnu.gdb.riscv.cpu","invalid PC");break;
            case reg_kind::fpr:
                require(f && r.architectural_index<32 && fprs.insert(r.architectural_index).second && r.bits==(double_fp?64u:32u) && r.name=="f"+std::to_string(r.architectural_index) && r.feature=="org.gnu.gdb.riscv.fpu","invalid FPR");break;
            case reg_kind::csr:
                require(r.architectural_index<4096 && csrs.insert(r.architectural_index).second,"duplicate or invalid CSR index");
                if(r.architectural_index>=1 && r.architectural_index<=3) {
                    const char* names_fp[]={"","fflags","frm","fcsr"};
                    require(r.bits==32 && r.name==names_fp[r.architectural_index] && (r.feature=="org.gnu.gdb.riscv.fpu" || r.feature=="org.gnu.gdb.riscv.csr"),"invalid FP control CSR");
                    require(r.feature!="org.gnu.gdb.riscv.fpu" || f,"FP feature requires F");
                } else require(r.bits==h.xlen && r.feature=="org.gnu.gdb.riscv.csr","invalid CSR");
                break;
            default:require(false,"unknown register kind");
            }
        }
        require(gprs.size()==h.gpr_count && pcs==1,"missing GPR or PC");
        require(!f || (fprs.size()==32 && csrs.count(1) && csrs.count(2) && csrs.count(3)),"incomplete FP feature");
        require(size*2<=packet_limit,"register packet exceeds limit");
        std::sort(h.registers.begin(),h.registers.end(),[](const auto& a,const auto& b){return a.number<b.number;});
        require(same(desc.harts.front(),h),"heterogeneous hart schemas unsupported");
        register_bytes_=size;
    }
    require(desc.memory.size()<=128 && desc.operations.max_points<=4096,"descriptor capacity exceeded");
    std::sort(desc.memory.begin(),desc.memory.end(),[](const auto& a,const auto& b){return a.address<b.address;});
    std::uint64_t previous_end=0;
    for(const auto& r:desc.memory) {
        require(r.kind==region_kind::rom || r.kind==region_kind::ram,"unknown region kind");
        require(r.length && r.address<=UINT64_MAX-r.length && r.address>=previous_end,"overlapping or wrapping region");
        require(r.kind!=region_kind::rom || !r.writable,"ROM cannot grant ordinary writes");
        require(!r.software_patch || (r.readable && desc.operations.software_points),"patch region requires capability");
        previous_end=r.address+r.length;
    }
    require(desc.readonly_monitor_prefixes.size()<=64,"too many monitor prefixes");
    std::set<std::string> prefixes;
    for(const auto& prefix:desc.readonly_monitor_prefixes) {
        require(!prefix.empty() && prefix.size()<=128 && prefix.front()!=' ' && prefix.back()!=' ' && prefixes.insert(prefix).second,"invalid monitor prefix");
        for(unsigned char c:prefix) require(std::isalnum(c)||c==' '||c=='_'||c=='-'||c=='.',"invalid monitor prefix character");
        require(prefix.find("  ")==std::string::npos,"noncanonical monitor prefix");
    }
}
const reg_desc* schema::find_register(std::uint32_t number) const {
    const auto& regs=registers();
    auto i=std::lower_bound(regs.begin(),regs.end(),number,[](const auto& r,auto n){return r.number<n;});
    return i==regs.end() || i->number!=number?nullptr:&*i;
}
bool schema::has_hart(hart_id id) const {
    return std::any_of(description_.harts.begin(),description_.harts.end(),[id](const auto& h){return h.id==id;});
}
std::string schema::target_xml() const {
    std::string out="<?xml version=\"1.0\"?><!DOCTYPE target SYSTEM \"gdb-target.dtd\"><target><architecture>riscv:rv"+std::to_string(description_.harts.front().xlen)+"</architecture>";
    std::vector<std::string> features;
    for(const auto& r:registers()) if(std::find(features.begin(),features.end(),r.feature)==features.end()) features.push_back(r.feature);
    for(const auto& feature:features) {
        out+="<feature name=\""+feature+"\">";
        for(const auto& r:registers()) if(r.feature==feature) {
            out+="<reg name=\""+r.name+"\" bitsize=\""+std::to_string(r.bits)+"\" regnum=\""+std::to_string(r.number)+"\"";
            if(r.kind==reg_kind::pc) out+=" type=\"code_ptr\"";
            if(r.kind==reg_kind::fpr) out+=" type=\""+std::string(r.bits==64?"ieee_double":"ieee_single")+"\"";
            out+="/>";
        }
        out+="</feature>";
    }
    return out+"</target>";
}
std::string schema::memory_xml() const {
    std::string out="<?xml version=\"1.0\"?><!DOCTYPE memory-map SYSTEM \"memory-map.dtd\"><memory-map>";
    for(const auto& r:description_.memory) out+="<memory type=\""+std::string(r.kind==region_kind::rom?"rom":"ram")+"\" start=\"0x"+hx(r.address)+"\" length=\"0x"+hx(r.length)+"\"/>";
    return out+"</memory-map>";
}
}
