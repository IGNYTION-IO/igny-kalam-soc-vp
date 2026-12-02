// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : semantics.cpp
// Created     : 2026-11-13
// Description : RV32I semantics tests with independent instruction encoders.
// =============================================================================
#include <kalam/cpu/iss.hpp>
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <set>
#include <string>
#include <random>
#include <kalam.h>
using namespace kalam::cpu;

// Independent test encoders, from the normative RV32I instruction listing.
std::uint32_t I(unsigned op,unsigned rd,unsigned f,unsigned a,std::uint32_t imm) {
    return ((imm & 4095)<<20)|(a<<15)|(f<<12)|(rd<<7)|op;
}
std::uint32_t R(unsigned rd,unsigned f,unsigned a,unsigned b,unsigned f7=0) {
    return (f7<<25)|(b<<20)|(a<<15)|(f<<12)|(rd<<7)|0x33;
}
std::uint32_t S(unsigned f,unsigned a,unsigned b,std::uint32_t imm) {
    return ((imm & 0xfe0)<<20)|(b<<20)|(a<<15)|(f<<12)|((imm & 31)<<7)|0x23;
}
std::uint32_t B(unsigned f,unsigned a,unsigned b,std::uint32_t imm) {
    return ((imm & 0x1000)<<19)|((imm & 0x7e0)<<20)|(b<<20)|(a<<15)|(f<<12)|
           ((imm & 30)<<7)|((imm & 0x800)>>4)|0x63;
}
std::uint32_t J(unsigned rd,std::uint32_t imm) {
    return ((imm & 0x100000)<<11)|((imm & 0x7fe)<<20)|((imm & 0x800)<<9)|
           (imm & 0xff000)|(rd<<7)|0x6f;
}
edge_result step(iss& c,std::uint32_t word,std::optional<std::uint32_t> data=std::nullopt) {
    return c.commit(c.resolve(c.prepare(word),data));
}
void li(iss& c,unsigned rd,std::uint32_t value) {
    assert(step(c,((value+0x800u)&0xfffff000u)|(rd<<7)|0x37).retired);
    assert(step(c,I(0x13,rd,0,rd,value)).retired);
}
std::set<std::string> forms;

void arithmetic() {
    struct vector { const char* name; unsigned f,f7; std::uint32_t expected; };
    for (const auto& v : {vector{"ADD",0,0,0x80000021}, {"SUB",0,32,0x7fffffdf},
            {"SLL",1,0,0}, {"SLT",2,0,1}, {"SLTU",3,0,0}, {"XOR",4,0,0x80000021},
            {"SRL",5,0,0x40000000}, {"SRA",5,32,0xc0000000}, {"OR",6,0,0x80000021}, {"AND",7,0,0}}) {
        iss c; c.reset(); li(c,1,0x80000000); li(c,2,33);
        const auto pc = c.state().pc;
        auto p = c.prepare(R(3,v.f,1,2,v.f7));
        auto r = c.resolve(p);
        assert(r.retires() && c.state().pc==pc && c.state().x[3]==0);
        auto e = c.commit(r);
        assert(e.retired && e.register_write && e.rd==3 && e.value==v.expected);
        assert(c.state().x[3]==v.expected && c.state().pc==pc+4);
        forms.insert(v.name);
    }
    for (const auto& v : {vector{"ADDI",0,0,0x80000000}, {"SLTI",2,0,1}, {"SLTIU",3,0,1},
            {"XORI",4,0,0x7ffffffe}, {"ORI",6,0,0xffffffff}, {"ANDI",7,0,0x80000001}}) {
        iss c; c.reset(); li(c,1,0x80000001);
        assert(step(c,I(0x13,3,v.f,1,0xfff)).retired);
        assert(c.state().x[3]==v.expected); forms.insert(v.name);
    }
    for (const auto& v : {vector{"SLLI",1,0,0x80000000}, {"SRLI",5,0,1}, {"SRAI",5,32,0xffffffff}}) {
        iss c; c.reset(); li(c,1,0x80000001);
        assert(step(c,I(0x13,3,v.f,1,(v.f7<<5)|31)).retired);
        assert(c.state().x[3]==v.expected); forms.insert(v.name);
        li(c,2,32);
        assert(step(c,R(3,v.f,1,2,v.f7)).retired && c.state().x[3]==0x80000001);
        li(c,2,16);
        assert(step(c,R(3,v.f,1,2,v.f7)).retired);
        assert(c.state().x[3]==(v.f==1?0x00010000u:v.f7?0xffff8000u:0x00008000u));
    }
    iss c; c.reset();
    step(c,0xfffff0b7); // LUI x1,0xfffff
    assert(c.state().x[1]==0xfffff000); forms.insert("LUI");
    const auto pc = c.state().pc;
    step(c,0x80000117); // AUIPC x2,0x80000
    assert(c.state().x[2]==pc+0x80000000u); forms.insert("AUIPC");
    step(c,I(0x13,0,0,0,123));
    assert(c.state().x[0]==0);
    li(c,1,0xffffffff); step(c,I(0x13,1,0,1,1));
    assert(c.state().x[1]==0); // Overflow wraps without signed C++ overflow.
}

void jumps() {
    for (const auto& v : {std::pair<unsigned,bool>{0,false},{1,true},{4,true},{5,false},{6,false},{7,true}}) {
        iss c; c.reset(); li(c,1,0x80000000); li(c,2,1);
        const auto pc = c.state().pc;
        assert(step(c,B(v.first,1,2,8)).retired);
        assert(c.state().pc==pc+(v.second?8:4));
        forms.insert(v.first==0?"BEQ":v.first==1?"BNE":v.first==4?"BLT":v.first==5?"BGE":v.first==6?"BLTU":"BGEU");
    }
    iss c; c.reset();
    assert(step(c,B(1,0,0,2)).retired && c.state().pc==4); // Untaken misaligned target.
    auto e = step(c,B(0,0,0,2));
    assert(!e.retired && e.halted && e.cause==halt_reason::misaligned_target && c.state().pc==4);
    c.reset(); li(c,1,0x101);
    auto p = c.prepare(I(0x67,1,0,1,0)); // rd aliases rs1; target uses old x1.
    const auto pc = c.state().pc;
    e = c.commit(c.resolve(p));
    assert(e.retired && c.state().pc==0x100 && c.state().x[1]==pc+4); forms.insert("JALR");
    c.reset(); li(c,1,0x103); p = c.prepare(I(0x67,1,0,1,0));
    assert(!p.retires() && p.cause()==halt_reason::misaligned_target);
    e = c.commit(c.resolve(p)); assert(!e.register_write && c.state().x[1]==0x103);
    for (auto offset : {std::uint32_t(4),std::uint32_t(-4),0x000ffffcu,0xfff00000u}) {
        c.reset(); step(c,0x13);
        const auto before = c.state().pc;
        assert(step(c,J(3,offset)).retired);
        assert(c.state().pc==before+offset && c.state().x[3]==before+4);
    }
    forms.insert("JAL");
    c.reset(); p = c.prepare(J(1,2));
    assert(p.cause()==halt_reason::misaligned_target && p.memory().operation==memory_op::none);
    for (auto offset : {std::uint32_t(-4096),std::uint32_t(-4),4u,4092u}) {
        c.reset(); step(c,0x13);
        const auto before=c.state().pc;
        assert(step(c,B(0,0,0,offset)).retired && c.state().pc==before+offset);
    }
    c.reset(); li(c,1,0xffffffff);
    assert(step(c,I(0x67,2,0,1,5)).retired && c.state().pc==4);
}

void memory() {
    struct vector { const char* name; unsigned f,offset; std::uint32_t value; };
    for (const auto& v : {vector{"LB",0,2,0xffffffff}, {"LB",0,3,0xffffff80},
            {"LH",1,0,0x7f01}, {"LH",1,2,0xffff80ff}, {"LW",2,0,0x80ff7f01},
            {"LBU",4,3,0x80}, {"LHU",5,2,0x80ff}}) {
        iss c; c.reset(); li(c,1,0x10000000);
        auto p = c.prepare(I(3,3,v.f,1,v.offset));
        assert(p.memory().operation==memory_op::load && p.memory().address==0x10000000+v.offset);
        assert(p.retires());
        try { c.resolve(p); assert(false); } catch(const std::logic_error&) {}
        auto r = c.resolve(p,0x80ff7f01);
        assert(c.state().x[3]==0 && r.retires());
        assert(c.commit(r).retired && c.state().x[3]==v.value);
        forms.insert(v.name);
    }
    for (unsigned f=0; f<3; ++f) {
        const unsigned width = 1u<<f;
        for (unsigned offset=0; offset<4; offset+=width) {
            iss c; c.reset(); li(c,1,0x10000000); li(c,2,0x89abcdef);
            auto p = c.prepare(S(f,1,2,offset));
            const auto& m = p.memory();
            assert(m.operation==memory_op::store && m.address==0x10000000+offset && m.width==width);
            assert(m.byte_enables==(((1u<<width)-1)<<offset));
            assert(m.wdata==(f==0?(0xefu<<(offset*8)):f==1?(0xcdefu<<(offset*8)):0x89abcdefu));
            assert(c.commit(c.resolve(p)).retired);
        }
        forms.insert(f==0?"SB":f==1?"SH":"SW");
    }
    for (bool store : {false,true}) for (unsigned f=1; f<=2; ++f) {
        iss c; c.reset(); li(c,1,0x10000001); li(c,2,123);
        const auto pc = c.state().pc;
        auto p = c.prepare(store?S(f,1,2,0):I(3,2,f,1,0));
        assert(!p.retires() && p.memory().operation==memory_op::none);
        auto e = c.commit(c.resolve(p));
        assert(!e.retired && !e.register_write && e.halted && c.state().pc==pc && c.state().x[2]==123);
        assert(e.cause==(store?halt_reason::misaligned_store:halt_reason::misaligned_load));
    }
    iss c; c.reset(); li(c,1,0xffffffff);
    auto p = c.prepare(I(3,0,2,1,1)); // Load to x0 still accesses the bus.
    assert(p.memory().operation==memory_op::load && p.memory().address==0);
    assert(!c.commit(c.resolve(p,0x1234)).register_write && c.state().x[0]==0);
    c.reset(); li(c,1,0x10000004);
    p=c.prepare(I(3,2,2,1,std::uint32_t(-4)));
    assert(p.memory().address==0x10000000);
    c.commit(c.resolve(p,0x12345678));
    p=c.prepare(S(2,1,2,std::uint32_t(-4)));
    assert(p.memory().address==0x10000000 && p.memory().wdata==0x12345678);
    c.reset(); li(c,1,0x10000001);
    p=c.prepare(I(3,2,5,1,0));
    assert(p.cause()==halt_reason::misaligned_load && p.memory().operation==memory_op::none);
    c.reset(); li(c,1,SOC_SIMCTL0_EXIT_ADDR);
    p = c.prepare(S(2,1,0,0));
    auto r = c.resolve(p);
    assert(r.retires() && r.clock_eligible() && r.memory().operation==memory_op::store);
    const auto e = c.commit(r);
    assert(e.retired && e.clock_eligible && !e.halted); // EXIT is an ordinary retiring store.
}

void lifecycle() {
    iss c;
    try { c.prepare(0x13); assert(false); } catch(const std::logic_error&) {}
    auto initial = c.prepare(0xffffffff,{false,false});
    assert(!initial.retires() && initial.memory().operation==memory_op::none);
    c.commit(c.resolve(initial));
    assert(c.state().initialized && c.state().pc==0 && !c.state().halted);
    for (auto word : {0x00000073u,0x00100073u,0x00000000u,0x0000100fu,0x30200073u,0x02000033u}) {
        c.reset(); li(c,1,123);
        const auto pc = c.state().pc;
        auto e = step(c,word);
        assert(e.halted && !e.retired && e.clock_eligible && !e.register_write);
        assert(c.state().pc==pc && c.state().x[1]==123);
        assert(e.cause==(word==0x73?halt_reason::ecall:word==0x100073?halt_reason::ebreak:halt_reason::illegal));
        e = step(c,I(0x13,1,0,0,9));
        assert(!e.retired && e.clock_eligible && c.state().pc==pc && c.state().x[1]==123);
    }
    // Synchronised controls are known before issue. No access even in the first asserted cycle.
    for (control ctrl : {control{false,false},control{true,true}}) {
        c.reset(); li(c,1,0x10000000); li(c,2,55);
        auto old = c.resolve(c.prepare(S(2,1,2,0)));
        auto p = c.prepare(S(2,1,2,0),ctrl);
        assert(!p.retires() && p.memory().operation==memory_op::none);
        auto e = c.commit(c.resolve(p));
        assert(!e.retired && !e.clock_eligible && c.state().pc==0 && c.state().x[2]==0 && !c.state().halted);
        try { c.commit(old); assert(false); } catch(const std::logic_error&) {}
        assert(step(c,0x00100093).retired && c.state().x[1]==1); // First released execution starts at 0.
    }
    c.reset(); auto r = c.resolve(c.prepare(0x13)); c.commit(r);
    try { c.commit(r); assert(false); } catch(const std::logic_error&) {}
    c.reset(); auto p = c.prepare(0x13); c.reset();
    try { c.resolve(p); assert(false); } catch(const std::logic_error&) {}
    iss other; other.reset();
    try { other.resolve(c.prepare(0x13)); assert(false); } catch(const std::logic_error&) {}
    c.reset();
    try { c.resolve(c.prepare(0x13),1); assert(false); } catch(const std::logic_error&) {}
    std::mt19937 random(101);
    for (unsigned n=0;n<256;++n) {
        const auto word = (random() & 0xffff8f80u) | 0x0f; // Any fields; funct3=0.
        const auto e = step(c,word);
        assert(e.retired && !e.register_write && !e.halted);
    }
}

void encoding_sweep() {
    // Explicit match/mask oracle from the normative listing, not the decoder's switch.
    struct pattern {std::uint32_t mask,value;};
    const pattern allowed[] = {
        {0x7f,0x37},{0x7f,0x17},{0x7f,0x6f},{0x707f,0x67},
        {0x707f,0x63},{0x707f,0x1063},{0x707f,0x4063},{0x707f,0x5063},{0x707f,0x6063},{0x707f,0x7063},
        {0x707f,0x03},{0x707f,0x1003},{0x707f,0x2003},{0x707f,0x4003},{0x707f,0x5003},
        {0x707f,0x23},{0x707f,0x1023},{0x707f,0x2023},
        {0x707f,0x13},{0x707f,0x2013},{0x707f,0x3013},{0x707f,0x4013},{0x707f,0x6013},{0x707f,0x7013},
        {0xfe00707f,0x1013},{0xfe00707f,0x5013},{0xfe00707f,0x40005013},
        {0xfe00707f,0x33},{0xfe00707f,0x40000033},{0xfe00707f,0x1033},{0xfe00707f,0x2033},
        {0xfe00707f,0x3033},{0xfe00707f,0x4033},{0xfe00707f,0x5033},{0xfe00707f,0x40005033},
        {0xfe00707f,0x6033},{0xfe00707f,0x7033},{0x707f,0x0f},
        {UINT32_MAX,0x73},{UINT32_MAX,0x100073}
    };
    iss c; c.reset(); unsigned count=0;
    for (unsigned operands : {0u,0x01ff8f80u,0x00100000u})
        for (unsigned opcode=0;opcode<128;++opcode) for (unsigned f3=0;f3<8;++f3)
            for (unsigned f7=0;f7<128;++f7) {
                const auto word = (f7<<25)|(f3<<12)|opcode|operands;
                bool legal=false;
                for (const auto& p:allowed) legal |= (word&p.mask)==p.value;
                assert((c.prepare(word).cause()!=halt_reason::illegal)==legal);
                ++count;
            }
    std::cout << "ENCODING_SWEEP_OK " << count << " words\n";
}

int main() {
    arithmetic(); jumps(); memory(); lifecycle(); encoding_sweep();
    assert(forms.size()==37);
    std::cout << "ISS_SEMANTICS_OK 37 RV32I forms plus FENCE, halts and lifecycle\n";
}
