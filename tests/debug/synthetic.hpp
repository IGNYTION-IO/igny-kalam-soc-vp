// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : synthetic.hpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol synthetic component.
// =============================================================================
#pragma once
#include "description.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <tuple>
namespace test {
using namespace riscv::debug;
inline bool equal(token a,token b) {return a.epoch==b.epoch && a.sequence==b.sequence && a.revision==b.revision;}
inline bytes little(std::uint64_t n,unsigned bits=32) {bytes v(bits/8);for(auto& b:v){b=n&255;n>>=8;}return v;}
inline std::uint64_t integer(const bytes& v) {std::uint64_t n=0;for(std::size_t i=0;i<v.size();++i)n|=std::uint64_t(v[i])<<(8*i);return n;}
struct options {
    unsigned gprs=32,xlen=32,fp=0;
    bool two_harts=false,omitted_map=false,unreadable=false,legacy_watch=false,postcommit=false;
    bool exit=false,read=false,unchanged=false,idle=false,no_patch=false;
    bool refuse_resume=false;
    std::uint64_t access_address=0x100;
};
// A deliberately small executable target, not an ISA simulator or real binding.
class synthetic final: public target {
public:
    explicit synthetic(options opts={}): config(opts),desc(test::describe(opts.gprs,opts.xlen,opts.fp)) {
        desc.memory.back().readable=!opts.unreadable;
        if(opts.no_patch){desc.operations.software_points=false;for(auto& r:desc.memory)r.software_patch=false;}
        if(opts.two_harts) {auto h=desc.harts.front();h.id=7;desc.harts.push_back(h);}
        if(opts.omitted_map) desc.memory.erase(std::remove_if(desc.memory.begin(),desc.memory.end(),[&](const auto& r){return opts.access_address>=r.address && opts.access_address<r.address+r.length;}),desc.memory.end());
        for(const auto& h:desc.harts) for(const auto& r:h.registers) regs[h.id][r.number]=little(r.kind==reg_kind::gpr?(r.architectural_index?4096+r.architectural_index:0):r.kind==reg_kind::pc?(opts.idle?32:0):8192+r.architectural_index,r.bits);
        memory.resize(0x1000);
        const std::uint32_t code[]={0x10a02023,0x10a02223,0x00100073};
        for(unsigned i=0;i<3;++i) for(unsigned j=0;j<4;++j) memory[i*4+j]=code[i]>>(j*8);
        if(opts.exit) {for(unsigned j=0;j<4;++j)memory[j]=0x00000013u>>(j*8);}
        state={{1,1,0},1,stop_kind::attach,5,false,std::nullopt,std::nullopt,{}};
    }
    const description& describe() const override {return desc;}
    result<stop_record> inspect() const override {if(running)return error{error_kind::busy,"running"};return state;}
    result<std::vector<reg_value>> read_registers(token t,hart_id h,const std::vector<std::uint32_t>& numbers) const override {
        if(auto e=validate(t,h))return *e;
        std::vector<reg_value> values;
        for(auto n:numbers) {auto i=regs.at(h).find(n);if(i==regs.at(h).end())return error{error_kind::range,"unknown register"};values.push_back({n,i->second});}
        ++register_reads;return values;
    }
    result<token> write_registers(token t,hart_id h,const std::vector<reg_value>& values) override {
        if(auto e=validate(t,h))return *e;
        if(state.terminal)return error{error_kind::terminal,"terminal"};
        std::set<std::uint32_t> seen;
        for(const auto& v:values) {
            auto i=regs.at(h).find(v.number);if(i==regs.at(h).end() || !seen.insert(v.number).second || i->second.size()!=v.value.size())return error{error_kind::range,"invalid register set"};
            const auto& r=*std::find_if(desc.harts.front().registers.begin(),desc.harts.front().registers.end(),[&](const auto& r){return r.number==v.number;});
            if((!r.writable && i->second!=v.value)||(r.kind==reg_kind::pc && integer(v.value)%4))return error{error_kind::capability,"immutable register or misaligned PC"};
        }
        bool changed=false;for(const auto& v:values){changed|=regs[h][v.number]!=v.value;regs[h][v.number]=v.value;}
        ++register_writes;if(changed)++state.state.revision;return state.state;
    }
    result<bytes> read_memory(token t,hart_id h,std::uint64_t address,std::size_t length) const override {
        if(auto e=validate(t,h))return *e;
        if(address>memory.size() || length>memory.size()-address)return error{error_kind::range,"memory range"};
        if(config.unreadable && length && address<=config.access_address && config.access_address<address+length)return error{error_kind::access,"value is not debug-readable; use awatch"};
        ++memory_reads;return bytes(memory.begin()+address,memory.begin()+address+length);
    }
    result<token> write_memory(token t,hart_id h,std::uint64_t address,const bytes& values) override {
        if(auto e=validate(t,h))return *e;
        if(state.terminal)return error{error_kind::terminal,"terminal"};
        if(address<0x100 || address>0x200 || values.size()>0x200-address)return error{error_kind::capability,"no atomic writer"};
        bool changed=!std::equal(values.begin(),values.end(),memory.begin()+address);
        std::copy(values.begin(),values.end(),memory.begin()+address);++memory_writes;if(changed)++state.state.revision;return state.state;
    }
    result<token> change_point(token t,hart_id h,point p,bool insert) override {
        if(auto e=validate(t,h))return *e;
        if(state.terminal)return error{error_kind::terminal,"terminal"};
        if(p.kind==point_kind::write && !config.legacy_watch && config.unreadable)return error{error_kind::capability,"value is not debug-readable; use awatch"};
        const auto key=std::make_tuple(h,p.kind,p.address,p.length);
        if(insert && !points.count(key) && points.size()>=desc.operations.max_points)return error{error_kind::capacity,"point capacity"};
        if(p.kind==point_kind::software_execute && p.address+4<=memory.size()) {
            if(insert && !points.count(key)) {
                saved[p.address]=bytes(memory.begin()+p.address,memory.begin()+p.address+4);
                std::copy(trap.begin(),trap.end(),memory.begin()+p.address);
            } else if(!insert && points.count(key)) {
                if(!std::equal(trap.begin(),trap.end(),memory.begin()+p.address))return error{error_kind::access,"patch restore mismatch"};
                std::copy(saved[p.address].begin(),saved[p.address].end(),memory.begin()+p.address);saved.erase(p.address);
            }
        }
        if(insert)points.insert(key);else points.erase(key);
        ++point_changes;return state.state;
    }
    result<accepted> resume(token t,const std::vector<run_action>& actions) override {
        if(auto e=validate(t,state.hart))return *e;
        if(state.terminal)return error{error_kind::terminal,"terminal"};
        if(config.refuse_resume)return error{error_kind::capability,"resume refused by fixture"};
        std::set<hart_id> seen;
        for(const auto& a:actions)if(!regs.count(a.hart)||!seen.insert(a.hart).second||(a.new_pc && *a.new_pc%4))return error{error_kind::range,"invalid run actions"};
        if(actions.empty())return error{error_kind::range,"empty resume"};
        for(const auto& a:actions)if(a.new_pc)regs[a.hart][32]=little(*a.new_pc,config.xlen);
        pending=actions;running=true;++resumes;return accepted{};
    }
    void request_halt_all() noexcept override {halt=true;++halt_requests;}
    result<std::string> monitor(token t,const std::vector<std::string>& words) const override {
        if(auto e=validate(t,state.hart))return *e;
        if(words==std::vector<std::string>{"state"})return std::string("synthetic stopped\n");
        if(words==std::vector<std::string>{"stats"})return std::string("executed=")+std::to_string(executed.size())+" effects="+std::to_string(effects)+"\n";
        return error{error_kind::capability,"unknown read-only query"};
    }
    void tick() {
        if(!running) {if(halt){halt=false;emit(stop_kind::interrupt,2);}return;}
        if(halt){halt=false;emit(stop_kind::interrupt,2);return;}
        auto action=pending.front();state.hart=action.hart;auto pc=integer(regs[action.hart][32]);
        if(config.idle){return;}
        auto key=std::make_pair(pc,state.state.revision);
        bool suppress=last_hit && *last_hit==key;
        if(suppress)last_hit.reset();
        for(const auto& p:points)if(std::get<0>(p)==action.hart && std::get<2>(p)==pc && (std::get<1>(p)==point_kind::hardware_execute || std::get<1>(p)==point_kind::software_execute) && !suppress) {
            last_hit=key;emit(std::get<1>(p)==point_kind::hardware_execute?stop_kind::hardware_break:stop_kind::software_break,5);return;
        }
        const bool accessing=config.exit?pc==4:pc==0;
        if(accessing && !suppress)for(const auto& p:points) {
            const auto kind=std::get<1>(p);
            if(std::get<0>(p)==action.hart && kind!=point_kind::hardware_execute && kind!=point_kind::software_execute && config.access_address<std::get<2>(p)+std::get<3>(p) && std::get<2>(p)<config.access_address+4 && (kind==point_kind::access || (config.read?kind==point_kind::read:kind==point_kind::write))) {
                if(config.postcommit)execute(pc,action.hart);
                last_hit=key;emit(kind==point_kind::access?stop_kind::access_watch:kind==point_kind::read?stop_kind::read_watch:stop_kind::write_watch,5,config.access_address);return;
            }
        }
        execute(pc,action.hart);
        if(config.exit && pc==4){++exits;emit(stop_kind::exit,0,std::nullopt,0);return;}
        if(pc>=8){emit(stop_kind::exit,0,std::nullopt,0);return;}
        if(action.kind==run_kind::single_step)emit(stop_kind::step,5);
    }
    void emit(stop_kind kind,unsigned signal,std::optional<std::uint64_t> address={},std::optional<std::uint64_t> exit={}) {
        running=false;++state.state.sequence;state.reason=kind;state.signal=signal;state.address=address;state.exit_value=exit;state.terminal=kind==stop_kind::exit;
        if(sink)sink->stopped(state);
    }
    std::optional<error> validate(token t,hart_id h) const {
        if(!equal(t,state.state))return error{error_kind::stale,"stale stop token"};
        if(running)return error{error_kind::busy,"running"};
        if(!regs.count(h))return error{error_kind::range,"unknown hart"};
        return {};
    }
    void execute(std::uint64_t pc,hart_id hart) {
        executed.push_back(pc);
        if((config.exit && pc==4)||(!config.exit && pc==0)) {
            ++effects;if(!config.read && !config.unchanged)memory[config.access_address]=42;
        }
        if(pc==4 && !config.exit){memory[0x104]=102;++sentinels;}
        regs[hart][32]=little(pc+4,config.xlen);
    }
    options config;description desc;stop_record state{};stop_sink* sink=nullptr;
    std::map<hart_id,std::map<std::uint32_t,bytes>> regs;
    bytes memory;std::set<std::tuple<hart_id,point_kind,std::uint64_t,std::uint64_t>> points;
    std::map<std::uint64_t,bytes> saved;const bytes trap={0x73,0,0x10,0};
    std::vector<run_action> pending;std::vector<std::uint64_t> executed;
    std::optional<std::pair<std::uint64_t,std::uint64_t>> last_hit;
    bool running=false,halt=false;
    unsigned resumes=0,register_writes=0,memory_writes=0,point_changes=0,halt_requests=0,effects=0,sentinels=0,exits=0;
    mutable unsigned register_reads=0,memory_reads=0;
};
}
