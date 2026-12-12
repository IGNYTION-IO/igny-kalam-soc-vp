// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : session_test.cpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol session test component.
// =============================================================================
#include "riscv/debug/session.hpp"
#include "riscv/debug/frame.hpp"
#include "synthetic.hpp"
#include "permissive.hpp"
#include <iostream>
#include <stdexcept>
using namespace riscv::debug;
void check(bool b,const std::string& m) {if(!b)throw std::runtime_error(m);}
std::string hex(const bytes& b) {const char* digits="0123456789abcdef";std::string s;for(auto c:b){s+=digits[c>>4];s+=digits[c&15];}return s;}
std::vector<std::string> drain(session& s) {
    std::vector<std::string> out;frame_decoder decoder;
    for(unsigned guard=0;guard<32;++guard) {
        auto wire=s.take_output();if(wire.empty())return out;
        for(const auto& e:decoder.feed(wire))if(e.kind==wire_kind::packet){out.push_back(e.data);s.feed("+");}
    }
    throw std::runtime_error("unbounded transmit queue");
}
std::vector<std::string> request(session& s,const std::string& p) {s.feed(encode_frame(p));return drain(s);}
std::string reply(session& s,const std::string& p) {auto r=request(s,p);check(r.size()==1,"one response expected for "+p);return r.front();}
int main() {
    try {
        {
            test::permissive_target t;t.state.terminal=true;t.state.reason=stop_kind::failure;t.state.signal=6;
            session s(t,[](auto){});
            check(reply(s,"P1=01000000")=="E07" && t.calls.register_write==0,"protocol terminal guard refuses before target call");
            check(reply(s,"M100,1:01")=="E07" && t.calls.memory_write==0,"terminal memory admission");
            check(reply(s,"Z1,0,4")=="E07" && t.calls.point==0,"terminal point admission");
            check(reply(s,"c")=="E07" && t.calls.resume==0,"terminal resume admission");
        }
        {
            test::permissive_target t;t.desc.operations.max_points=0;session s(t,[](auto){});
            check(reply(s,"Z1,0,4")=="E06" && t.calls.point==0,"protocol point capacity refuses before target call");
        }
        {
            test::permissive_target t;t.desc.memory[1].writable=false;session s(t,[](auto){});
            check(reply(s,"M100,1:01")=="E03" && t.calls.memory_write==0,"protocol memory write capability refuses before target call");
            check(reply(s,std::string("X100,1:")+char(1))=="E03" && t.calls.memory_write==0,"binary write capability admission");
        }
        {
            test::permissive_target t;t.desc.memory[1].readable=false;session s(t,[](auto){});
            check(reply(s,"m100,1")=="E08" && t.calls.memory_read==0,"protocol memory read capability refuses before target call");
        }
        {
            test::permissive_target t;t.desc.readonly_monitor_prefixes={"state"};session s(t,[](auto){});
            auto response=request(s,"qRcmd,73746174652d6578747261");
            check(response==std::vector<std::string>{"E03"} && t.calls.monitor==0,"protocol monitor allow-list refuses before target call");
        }
        for(unsigned fp:{0u,32u,64u}) {
            test::options o;o.xlen=64;o.fp=fp;test::synthetic t(o);
            t.desc.harts.front().registers.push_back({100,0x300,64,reg_kind::csr,"mstatus","org.gnu.gdb.riscv.csr",true});
            t.regs[1][100]=test::little(0x10001234,64);
            session s(t,[](auto){});t.sink=&s;
            const auto expected=33*8+(fp?32*fp/8+3*4:0)+8;
            check(reply(s,"g").size()==expected*2,"optional-feature packet size");
            check(reply(s,"p64")=="3412001000000000","descriptor-declared CSR number");
            check(reply(s,"P64=1122334455667788")=="OK" && reply(s,"p64")=="1122334455667788","64-bit CSR write/read");
            if(fp) {
                auto value=std::string(fp==64?"000000000000f03f":"0000803f");
                check(reply(s,"P21="+value)=="OK" && reply(s,"p21")==value,"descriptor-sized FPR access");
            }else check(reply(s,"p21")=="E02","absent FP register unavailable");
            auto all=reply(s,"g");check(reply(s,"G"+all)=="OK","optional-feature whole write includes immutable x0");
        }
        for(unsigned count:{16u,32u}) {
            test::options opt;opt.gprs=count;opt.two_harts=true;test::synthetic t(opt);
            unsigned kills=0;session s(t,[&](auto why){kills+=why==close_reason::killed;});t.sink=&s;
            check(reply(s,"qSupported:hwbreak+;swbreak+").find("PacketSize=1000")!=std::string::npos,"supported features");
            check(reply(s,"?").find("thread:1;")!=std::string::npos,"stop hart");
            auto g=reply(s,"g");check(g.size()==(count+1)*8,"g follows descriptor");
            check(reply(s,"p1")=="01100000" && reply(s,"p20")=="00000000","distinct register and PC");
            check(reply(s,count==16?"p10":"p21")=="E02","missing register refused");
            check(reply(s,"P1=78563412")=="OK" && reply(s,"p1")=="78563412","P write/read");
            check(reply(s,"P0=01000000")=="E03" && reply(s,"p0")=="00000000","immutable x0");
            check(reply(s,"P0=00000000")=="OK","idempotent x0");
            g=reply(s,"g");g.replace(8,8,"efbeadde");check(reply(s,"G"+g)=="OK" && reply(s,"p1")=="efbeadde","whole-register write");
            check(reply(s,"G"+g+"00")=="E02","whole-register write rejects excess data");
            auto before=t.regs;auto invalid=g;invalid.replace(0,8,"01000000");
            check(reply(s,"G"+invalid)=="E03" && t.regs==before,"G is atomic");
            check(reply(s,"G00")=="E02" && reply(s,"P1=gggggggg")=="E01","register size/hex checks");
            check(reply(s,"qfThreadInfo")=="m1,7" && reply(s,"qsThreadInfo")=="l","hart enumeration");
            check(reply(s,"Hg7")=="OK" && reply(s,"p1")=="01100000","hart selection");
            check(reply(s,"Hg9")=="E02" && reply(s,"T7")=="OK" && reply(s,"T9")=="E02","unknown harts");
            check(reply(s,"Hg0")=="OK" && reply(s,"Hc-1")=="OK","any/current and all execution selectors");
            check(reply(s,"M100,4:01020304")=="OK" && reply(s,"m100,4")=="01020304","hex memory writes");
            std::string x="X100,5:";x.append("#$}*",4);x.push_back('\3');
            check(reply(s,x)=="OK" && reply(s,"m100,5")=="23247d2a03","binary writes including raw Ctrl-C");
            auto mem=t.memory;auto writes=t.memory_writes;
            check(reply(s,"Mff,2:0102")=="E03" && t.memory==mem && t.memory_writes==writes,"cross-region write prevalidation");
            check(reply(s,"M100,4:00")=="E01" && reply(s,"Mffffffffffffffff,2:0000")=="E02","write bounds");
            check(reply(s,"m100,1000")=="E02" && reply(s,"mfffffffffffffffff,1")=="E01","oversize and overflow reads");
            check(reply(s,"X0,0:")=="OK" && t.memory_writes==writes,"zero write probe is no-op");
            auto xml_chunk=reply(s,"qXfer:features:read:target.xml:0,40");
            check(!xml_chunk.empty() && xml_chunk.front()=='m',"XML chunk continuation: "+xml_chunk);
            check(reply(s,"qXfer:features:read:target.xml:ffffffff,1")=="E02","XML offset bounds");
            check(reply(s,"qXfer:memory-map:read::0,fff").find("0x480")!=std::string::npos,"peripheral map");
            auto monitor=request(s,"qRcmd,"+hex(bytes{'s','t','a','t','e'}));
            check(monitor.size()==2 && monitor[0].front()=='O' && monitor[1]=="OK","read-only console monitor");
            auto queries=t.memory_reads;
            check(reply(s,"qRcmd,73746174652d6578747261")=="E03" && t.memory_reads==queries,"monitor token boundary");
            check(reply(s,"qRcmd,73746174653b726d")=="E01","monitor shell metacharacters refused");
            auto diag=request(s,"qRcmd,727370206c6173742d7265667573616c");check(diag.size()==2,"last refusal query reachable");
            check(reply(s,"vMustReplyEmpty").empty() && reply(s,"C05").empty(),"unsupported optional packets empty");
            ++t.state.state.epoch;before=t.regs;
            check(reply(s,"P1=01000000")=="E04" && t.regs==before,"stale token cannot edit");
            check(reply(s,"?").front()=='T',"refresh current stop");
            check(reply(s,"Z1,4,4")=="OK" && reply(s,"Z1,4,4")=="OK" && t.points.size()==1,"idempotent points");
            check(reply(s,"z1,4,4")=="OK" && t.points.empty(),"remove point");
            check(reply(s,"Z1,3,4")=="E02" && reply(s,"Z4,100,0")=="E02","invalid point ranges");
            check(reply(s,"vCont?")=="vCont;c;s","run actions");
            check(reply(s,"vCont;c:1;s:1")=="E02" && t.resumes==0,"all actions prevalidated");
            check(request(s,"s").empty() && t.resumes==1,"resume has no immediate OK");
            check(request(s,"s").empty() && t.resumes==1,"duplicate run cannot resume twice");
            check(reply(s,"P1=01000000")=="E05","running edit refused");
            t.tick();check(drain(s).front().front()=='T' && t.executed==std::vector<std::uint64_t>{0},"one step");
            check(reply(s,"Z1,4,4")=="OK","owned point before detach");
            check(reply(s,"D")=="OK" && s.closing()==close_reason::detached && t.points.empty() && t.running,"detach cleans points and resumes original target");
            check(s.cleanup_complete(),"successful detach records completed cleanup");
            s.connection_lost();check(t.halt_requests==0,"explicit detach is not a lost-client halt");
        }
        {
            test::options o;o.two_harts=true;test::synthetic t(o);session s(t,[](auto){});t.sink=&s;
            check(reply(s,"Hg-1")=="E02","all harts is ambiguous for register access");
            check(request(s,"vCont;s:7;c:-1").empty() && t.pending.size()==2 && t.pending[0].hart==7 && t.pending[0].kind==run_kind::single_step && t.pending[1].hart==1,"vCont -1 supplies the remaining hart action");
            t.tick();drain(s);
            check(reply(s,"qRcmd")=="E01" && reply(s,"D;2")=="E01","malformed supported packets have numeric errors");
        }
        {
            test::synthetic t;session s(t,[](auto){});t.sink=&s;
            check(reply(s,"Z2,100,4")=="OK","write watch inserted");
            request(s,"c");t.tick();auto response=drain(s);
            check(response.size()==1 && response[0].find(";watch:100;")!=std::string::npos,"write-watch reply identifies write rather than access");
        }
        {
            test::synthetic t;session s(t,[](auto){});t.sink=&s;
            s.feed(encode_frame("P1=01000000"));auto first=s.take_output();auto writes=t.register_writes;
            s.feed("-");check(s.take_output()==first.substr(1) && t.register_writes==writes,"nack retransmits encoded reply without mutator");
            s.feed(encode_frame("P1=01000000"));check(s.take_output()==first && t.register_writes==writes,"unacknowledged duplicate is not reexecuted");
            s.feed("+");
            check(reply(s,"QStartNoAckMode")=="OK","no-ack negotiation");
            s.feed(encode_frame("p1"));auto wire=s.take_output();check(wire.front()=='$',"no acknowledgments after negotiation");
            s.feed("-");check(s.take_output().empty(),"no-ack ignores nack");
            s.feed("\3");t.tick();
            check(t.halt_requests==0 && t.executed.empty(),"parked Ctrl-C does not arm a halt");
            auto resume=request(s,"c");check(resume.empty(),"continue waits");
            s.feed("\3");t.tick();check(drain(s).front().substr(0,3)=="T02" && t.executed.empty(),"out-of-frame Ctrl-C halt");
            auto changes=t.register_writes;s.feed("$P1=02000000#00");check(t.register_writes==changes,"bad checksum has no effect even in no-ack");
            s.connection_lost();check(s.closing()==close_reason::lost && s.cleanup_complete(),"stopped disconnect cleanup");
        }
        {
            test::options o;o.unreadable=true;o.access_address=0x480;test::synthetic t(o);session s(t,[](auto){});t.sink=&s;
            check(reply(s,"Z2,480,4")=="E03" && t.executed.empty(),"WO watch refused before execution");
            check(reply(s,"Z4,480,4")=="OK","WO awatch admitted");
            request(s,"c");t.tick();auto stop=drain(s);check(stop.size()==1 && stop[0].find("awatch:480;")!=std::string::npos && t.effects==0,"pre-access watch stop");
            request(s,"s");t.tick();drain(s);check(t.effects==1 && t.sentinels==0,"watch instruction executes once on explicit step");
        }
        {
            test::synthetic t;session s(t,[](auto){});t.sink=&s;
            check(reply(s,"Z0,0,4")=="OK" && t.memory[0]==0x73,"synthetic software patch lease");
            t.memory[0]=0;check(reply(s,"D")=="E08" && s.closing()==close_reason::active && !t.running,"restore mismatch retains failed stop");
        }
        {
            test::synthetic t;auto original=t.memory;session s(t,[](auto){});t.sink=&s;
            check(reply(s,"Z0,0,4")=="OK","owned patch before lost connection");
            request(s,"c");s.connection_lost();
            check(!s.cleanup_complete() && t.halt_requests==1,"running disconnect awaits settled halt");
            t.tick();check(s.cleanup_complete() && t.points.empty() && t.memory==original && t.executed.empty(),"lost-client cleanup restores owned patch without execution");
        }
        {
            test::synthetic t;session s(t,[](auto){});t.sink=&s;
            check(reply(s,"Z0,0,4")=="OK","owned patch before mismatch");
            t.memory[0]=0;s.connection_lost();
            check(!s.cleanup_complete() && s.last_refusal().find("restore mismatch")!=std::string::npos,"lost-client restore failure prevents replacement");
        }
        {
            // Cleanup before a refused detach must not authorize a later replacement.
            for(bool mismatch : {true,false}) {
                test::options opts;opts.refuse_resume=true;
                test::synthetic t(opts);const auto original=t.memory;
                session s(t,[](auto){});t.sink=&s;
                check(reply(s,"Z0,0,4")=="OK","owned patch before refused detach");
                check(reply(s,"D")=="E03" && s.closing()==close_reason::active &&
                      t.points.empty() && t.memory==original && !t.running,
                      "detach cleans points but stays active when resume is refused");
                check(!s.cleanup_complete(),"a refused detach has no completed close");
                check(reply(s,"Z0,4,4")=="OK","new patch after refused detach");
                if(mismatch)t.memory[4]=0;
                s.connection_lost();
                check(s.closing()==close_reason::lost && t.halt_requests==0 && t.executed.empty(),
                      "loss keeps the target parked");
                if(mismatch) {
                    check(t.points.size()==1 && s.last_refusal().find("restore mismatch")!=std::string::npos &&
                          !s.cleanup_complete(),"failed cleanup after refused detach must prevent replacement");
                } else {
                    check(s.cleanup_complete() && t.points.empty() && t.memory==original,
                          "successful cleanup after refused detach permits replacement");
                }
            }
        }
        {
            test::synthetic t;t.desc.operations.max_points=0;session s(t,[](auto){});t.sink=&s;
            check(reply(s,"Z1,0,4")=="E06" && t.point_changes==0,"point capacity prevalidation");
            t.emit(stop_kind::exit,0,std::nullopt,0x100);
            auto exited=drain(s);check(exited==std::vector<std::string>{"W00"} && t.state.exit_value==0x100,"wire exit truncation preserves full target value");
            check(reply(s,"P1=01000000")=="E07" && reply(s,"s")=="E07","terminal edits and runs refused");
            auto prior=t.state;s.stopped(prior);check(drain(s).empty(),"duplicate stop callback produces no second wire stop");
        }
        {
            test::synthetic t;session s(t,[](auto){});t.sink=&s;
            auto failure=t.state;++failure.state.sequence;failure.reason=stop_kind::failure;failure.signal=6;failure.terminal=true;
            t.state=failure;s.stopped(failure);check(drain(s)==std::vector<std::string>{"X06"},"failure cannot become a firmware exit");
        }
        {
            test::synthetic t;bool killed=false;session s(t,[&](auto c){killed=c==close_reason::killed;});t.sink=&s;
            check(request(s,"k").empty() && killed && s.closing()==close_reason::killed && t.exits==0,"kill is non-success and has no legacy reply");
        }
        std::cout<<"SESSION_PASS\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
