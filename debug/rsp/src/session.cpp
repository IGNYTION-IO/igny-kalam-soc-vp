// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : session.cpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol session component.
// =============================================================================
#include "riscv/debug/session.hpp"
#include "riscv/debug/frame.hpp"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <deque>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
namespace riscv::debug {
namespace {
bool starts(std::string_view s,std::string_view p) {return s.substr(0,p.size())==p;}
bool number(std::string_view s,std::uint64_t& n) {
    if(s.empty() || s.size()>16)return false;
    const auto r=std::from_chars(s.data(),s.data()+s.size(),n,16);
    return r.ec==std::errc{} && r.ptr==s.data()+s.size();
}
std::string hx(std::uint64_t n) {std::ostringstream s;s<<std::hex<<n;return s.str();}
std::string hex(const bytes& data) {
    constexpr char digits[]="0123456789abcdef";std::string out;out.reserve(data.size()*2);
    for(auto b:data){out+=digits[b>>4];out+=digits[b&15];}return out;
}
std::optional<bytes> unhex(std::string_view s) {
    if(s.size()%2)return {};
    bytes out;out.reserve(s.size()/2);
    for(std::size_t i=0;i<s.size();i+=2){std::uint64_t n;if(!number(s.substr(i,2),n))return {};out.push_back(static_cast<std::uint8_t>(n));}return out;
}
bool same(token a,token b) {return a.epoch==b.epoch && a.sequence==b.sequence && a.revision==b.revision;}
bool same(point a,point b) {return a.kind==b.kind && a.address==b.address && a.length==b.length;}
std::vector<std::string> words(std::string_view input) {
    std::vector<std::string> out;std::istringstream in{std::string(input)};std::string word;
    while(in>>word){if(out.size()==32 || word.size()>128)throw std::invalid_argument("monitor token limit");out.push_back(word);}return out;
}
}
class session::impl {
public:
    target& backend;schema layout;std::function<void(close_reason)> lifecycle;
    frame_decoder decoder;
    std::optional<stop_record> stop;
    hart_id general=0,execution=0;bool all_execution=true,running=false,no_ack=false;
    bool client_hw=false,client_sw=false,cleaned=false;
    close_reason close=close_reason::active;
    std::string refusal,wire,unacked,last_request,pending_run;
    std::deque<std::string> pending;
    struct owned_point {hart_id hart;point value;};
    std::vector<owned_point> owned;
    impl(target& t,std::function<void(close_reason)> events):backend(t),layout(t.describe()),lifecycle(std::move(events)) {
        if(!lifecycle)throw std::invalid_argument("lifecycle callback required");
        general=execution=layout.get().harts.front().id;
        auto current=backend.inspect();if(auto p=std::get_if<stop_record>(&current))stop=*p;
    }
    void append(std::string_view s) {
        if(wire.size()+s.size()>(packet_limit+4)*8)throw std::length_error("transmit batch limit");
        wire.append(s);
    }
    void flush() {
        while(!pending.empty() && (no_ack || unacked.empty())) {
            auto frame=std::move(pending.front());pending.pop_front();append(frame);
            if(!no_ack)unacked=std::move(frame);
        }
    }
    void reply(std::string_view payload) {
        if(close==close_reason::lost || close==close_reason::killed)return;
        if(pending.size()>=8)throw std::length_error("reply queue limit");
        pending.push_back(encode_frame(payload));flush();
    }
    void fail(unsigned code,std::string detail) {
        refusal="E0"+std::to_string(code)+": "+detail.substr(0,512);reply("E0"+std::to_string(code));
    }
    void fail(const error& e) {
        unsigned code=3;
        switch(e.kind) {
        case error_kind::not_ready:case error_kind::capability:code=3;break;
        case error_kind::busy:code=5;break;case error_kind::range:code=2;break;
        case error_kind::stale:code=4;break;case error_kind::terminal:code=7;break;
        case error_kind::capacity:code=6;break;case error_kind::access:code=8;break;
        }
        fail(code,e.detail);
    }
    bool ready(bool mutating=false) {
        if(running){fail(5,"target running");return false;}
        if(!stop){fail(3,"no initialized stop");return false;}
        if(mutating && stop->terminal){fail(7,"terminal target");return false;}
        return true;
    }
    bool range(std::uint64_t address,std::uint64_t length) const {
        if(length>UINT64_MAX-address)return false;
        if(layout.get().harts.front().xlen==32 && (address>UINT32_MAX || length>std::uint64_t(UINT32_MAX)+1-address))return false;
        return true;
    }
    const region* memory_region(std::uint64_t a,std::uint64_t n) const {
        for(const auto& r:layout.get().memory)if(a>=r.address && a-r.address<=r.length && n<=r.length-(a-r.address))return &r;
        return nullptr;
    }
    std::optional<bytes> read_regs(hart_id hart,const std::vector<std::uint32_t>& numbers) {
        auto result=backend.read_registers(stop->state,hart,numbers);
        if(auto e=std::get_if<error>(&result)){fail(*e);return {};}
        const auto& values=std::get<std::vector<reg_value>>(result);std::map<std::uint32_t,bytes> found;
        for(const auto& value:values)if(!found.emplace(value.number,value.value).second){fail(8,"duplicate register response");return {};}
        if(values.size()!=numbers.size()){fail(8,"incomplete register response");return {};}
        bytes out;
        for(auto n:numbers) {
            auto p=found.find(n);const auto* r=layout.find_register(n);
            if(!r || p==found.end() || p->second.size()!=r->bits/8){fail(8,"invalid register response width");return {};}
            out.insert(out.end(),p->second.begin(),p->second.end());
        }
        return out;
    }
    void edited(result<token> result) {
        if(auto e=std::get_if<error>(&result))fail(*e);
        else {stop->state=std::get<token>(result);reply("OK");}
    }
    void send_stop() {
        if(!stop)return;
        const auto& current=*stop;
        const auto signal=hex(bytes{current.signal});
        if(current.terminal) {
            if(current.reason==stop_kind::exit && current.exit_value)reply("W"+hex(bytes{static_cast<std::uint8_t>(*current.exit_value)}));
            else reply("X"+signal);
            return;
        }
        const auto pc=std::find_if(layout.registers().begin(),layout.registers().end(),[](const auto& r){return r.kind==reg_kind::pc;});
        auto value=read_regs(current.hart,{pc->number});if(!value)return;
        std::string payload="T"+signal+"thread:"+hx(current.hart)+";"+hx(pc->number)+":"+hex(*value)+";";
        if(current.reason==stop_kind::write_watch || current.reason==stop_kind::read_watch || current.reason==stop_kind::access_watch) {
            if(!current.address){fail(8,"watch stop without address");return;}
            payload+=std::string(current.reason==stop_kind::write_watch?"watch:":current.reason==stop_kind::read_watch?"rwatch:":"awatch:")+hx(*current.address)+";";
        } else if(current.reason==stop_kind::hardware_break && client_hw)payload+="hwbreak:;";
        else if(current.reason==stop_kind::software_break && client_sw)payload+="swbreak:;";
        reply(payload);
    }
    bool cleanup() {
        if(!stop || running)return false;
        while(!owned.empty()) {
            const auto p=owned.back();auto result=backend.change_point(stop->state,p.hart,p.value,false);
            if(auto e=std::get_if<error>(&result)){refusal="point cleanup: "+e->detail;if(close==close_reason::active)fail(*e);return false;}
            stop->state=std::get<token>(result);owned.pop_back();
        }
        return true;
    }
    void resume(std::vector<run_action> actions,const std::string& packet) {
        if(!ready(true))return;
        running=true;auto result=backend.resume(stop->state,actions);
        if(auto e=std::get_if<error>(&result)){running=false;fail(*e);return;}
        pending_run=packet;
    }
    void run_packet(const std::string& p) {
        if(running && p==pending_run)return;
        if(!ready(true))return;
        std::vector<run_action> actions;
        if(p[0]=='c' || p[0]=='s') {
            std::optional<std::uint64_t> pc;
            if(p.size()>1){std::uint64_t value;if(!number(std::string_view(p).substr(1),value)){fail(1,"invalid run address");return;}if(!range(value,1)){fail(2,"run address range");return;}pc=value;}
            const auto mode=p[0]=='s'?run_kind::single_step:run_kind::continue_run;
            if(all_execution && mode==run_kind::continue_run) {
                if(pc && layout.get().harts.size()!=1){fail(2,"ambiguous multi-hart PC");return;}
                for(const auto& h:layout.get().harts)actions.push_back({h.id,mode,pc});
            } else actions.push_back({execution,mode,pc});
        } else {
            std::set<hart_id> explicit_harts;
            std::optional<run_kind> fallback;
            auto tail=std::string_view(p).substr(6);
            if(tail.empty()){fail(1,"empty vCont");return;}
            while(!tail.empty()) {
                const auto end=tail.find(';');auto action=tail.substr(0,end);
                if(action.empty() || (action[0]!='c' && action[0]!='s')){fail(3,"unsupported vCont action");return;}
                auto mode=action[0]=='c'?run_kind::continue_run:run_kind::single_step;
                if(action.size()==1) {if(fallback){fail(2,"duplicate default action");return;}fallback=mode;}
                else {
                    if(action[1]!=':'){fail(1,"invalid vCont selector");return;}
                    if(action.substr(2)=="-1") {
                        if(fallback){fail(2,"duplicate default action");return;}
                        fallback=mode;
                    } else {
                        std::uint64_t id;
                        if(!number(action.substr(2),id)){fail(1,"invalid vCont hart");return;}
                        if(id==0)id=stop->hart;
                        if(!layout.has_hart(id) || !explicit_harts.insert(id).second){fail(2,"unknown or duplicate vCont hart");return;}
                        actions.push_back({id,mode,{}});
                    }
                }
                if(end==std::string_view::npos)break;
                tail.remove_prefix(end+1);if(tail.empty()){fail(1,"trailing vCont separator");return;}
            }
            if(fallback)for(const auto& h:layout.get().harts)if(!explicit_harts.count(h.id))actions.push_back({h.id,*fallback,{}});
        }
        resume(std::move(actions),p);
    }
    void registers(const std::string& p) {
        if(!ready(p[0]=='G' || p[0]=='P'))return;
        std::vector<std::uint32_t> numbers;std::vector<reg_value> values;
        const bool whole=p[0]=='g'||p[0]=='G',write=p[0]=='G'||p[0]=='P';
        if(whole) {
            if(p[0]=='g' && p.size()!=1){fail(1,"invalid g request");return;}
            for(const auto& r:layout.registers())numbers.push_back(r.number);
        } else {
            auto n=std::string_view(p).substr(1,p[0]=='P'?p.find('=')-1:std::string::npos);
            std::uint64_t id;if(!number(n,id)){fail(1,"invalid register number");return;}
            if(id>UINT32_MAX || !layout.find_register(static_cast<std::uint32_t>(id))){fail(2,"unknown register");return;}
            numbers.push_back(static_cast<std::uint32_t>(id));
        }
        if(!write){auto value=read_regs(general,numbers);if(value)reply(hex(*value));return;}
        auto encoded=std::string_view(p).substr(1);
        if(!whole){auto equal=p.find('=');if(equal==std::string::npos){fail(1,"missing register value");return;}encoded=std::string_view(p).substr(equal+1);}
        auto decoded=unhex(encoded);if(!decoded){fail(1,"invalid register value hex");return;}
        std::size_t expected=0;for(auto n:numbers)expected+=layout.find_register(n)->bits/8;
        if(decoded->size()!=expected){fail(2,"register value length");return;}
        std::size_t offset=0;
        for(auto n:numbers){const auto size=layout.find_register(n)->bits/8;values.push_back({n,bytes(decoded->begin()+offset,decoded->begin()+offset+size)});offset+=size;}
        edited(backend.write_registers(stop->state,general,values));
    }
    void memory(const std::string& p) {
        const bool write=p[0]!='m';if(!ready(write))return;
        const auto comma=p.find(','),colon=write?p.find(':'):p.size();std::uint64_t a,n;
        if(comma==std::string::npos || colon==std::string::npos || comma>colon || !number(std::string_view(p).substr(1,comma-1),a) || !number(std::string_view(p).substr(comma+1,colon-comma-1),n)){fail(1,"invalid memory request");return;}
        if(!range(a,n) || n>(write?packet_limit:packet_limit/2)){fail(2,"memory bounds");return;}
        if(write) {
            bytes value;
            if(p[0]=='M'){auto decoded=unhex(std::string_view(p).substr(colon+1));if(!decoded){fail(1,"memory hex");return;}value=std::move(*decoded);}
            else value=bytes(p.begin()+colon+1,p.end());
            if(value.size()!=n){fail(1,"memory length mismatch");return;}
            if(!n){reply("OK");return;}
            const auto* r=memory_region(a,n);if(!r || !r->writable){fail(3,"atomic memory writes unavailable in this range");return;}
            edited(backend.write_memory(stop->state,general,a,value));
        } else {
            if(!n){reply("");return;}
            const auto* r=memory_region(a,n);if(!r || !r->readable){fail(8,"range has no debug read capability");return;}
            auto result=backend.read_memory(stop->state,general,a,static_cast<std::size_t>(n));
            if(auto e=std::get_if<error>(&result))fail(*e);
            else if(std::get<bytes>(result).size()!=n)fail(8,"partial debug read");
            else reply(hex(std::get<bytes>(result)));
        }
    }
    void points(const std::string& p) {
        if(!ready(true))return;
        if(p.size()<2 || p[1]<'0' || p[1]>'4'){reply("");return;}
        if(p.size()<4 || p[2]!=','){fail(1,"point syntax");return;}
        const auto comma=p.find(',',3);std::uint64_t address,length;
        if(comma==std::string::npos || !number(std::string_view(p).substr(3,comma-3),address) || !number(std::string_view(p).substr(comma+1),length)){fail(1,"point range syntax");return;}
        const auto kind=p[1]=='0'?point_kind::software_execute:p[1]=='1'?point_kind::hardware_execute:p[1]=='2'?point_kind::write:p[1]=='3'?point_kind::read:point_kind::access;
        if(!length || !range(address,length) || ((p[1]=='0'||p[1]=='1') && (length!=4 || address%4))){fail(2,"point range");return;}
        const auto& caps=layout.get().operations;
        const bool capable=p[1]=='0'?caps.software_points:p[1]=='1'?caps.execute_points:p[1]=='2'?caps.write_watch:p[1]=='3'?caps.read_watch:caps.access_watch;
        if(!capable){if(p[1]=='0')reply("");else fail(3,"point capability absent");return;}
        if(kind==point_kind::software_execute) {auto* r=memory_region(address,length);if(!r || !r->software_patch){reply("");return;}}
        const point value{kind,address,length};
        auto found=std::find_if(owned.begin(),owned.end(),[&](const auto& x){return x.hart==general && same(x.value,value);});
        const bool insert=p[0]=='Z';
        if(insert && found==owned.end() && owned.size()>=caps.max_points){fail(6,"point capacity");return;}
        auto result=backend.change_point(stop->state,general,value,insert);
        if(auto e=std::get_if<error>(&result)){fail(*e);return;}
        stop->state=std::get<token>(result);
        if(insert && found==owned.end())owned.push_back({general,value});
        else if(!insert && found!=owned.end())owned.erase(found);
        reply("OK");
    }
    void xfer(const std::string& p) {
        const bool features=starts(p,"qXfer:features:read:");
        const auto prefix=std::string_view(features?"qXfer:features:read:":"qXfer:memory-map:read:").size();
        const auto colon=p.find(':',prefix),comma=colon==std::string::npos?colon:p.find(',',colon+1);
        std::uint64_t offset,length;
        if(colon==std::string::npos || comma==std::string::npos || !number(std::string_view(p).substr(colon+1,comma-colon-1),offset) || !number(std::string_view(p).substr(comma+1),length)){fail(1,"XML transfer syntax");return;}
        auto annex=std::string_view(p).substr(prefix,colon-prefix);
        if(annex!=(features?"target.xml":"")){reply("");return;}
        auto xml=features?layout.target_xml():layout.memory_xml();
        if(offset>xml.size() || !length){fail(2,"XML transfer range");return;}
        auto count=std::min<std::uint64_t>({length,xml.size()-offset,(packet_limit-1)/2});
        reply(std::string(offset+count<xml.size()?"m":"l")+xml.substr(static_cast<std::size_t>(offset),static_cast<std::size_t>(count)));
    }
    void monitor(const std::string& p) {
        if(!ready())return;
        auto decoded=unhex(std::string_view(p).substr(6));
        if(!decoded || decoded->empty() || decoded->size()>512){fail(1,"monitor length or encoding");return;}
        for(unsigned char c:*decoded)if(!(std::isalnum(c)||c==' '||c=='\t'||c=='_'||c=='-'||c=='.'||c==':'||c=='['||c==']')){fail(1,"monitor character");return;}
        std::vector<std::string> query;
        try{query=words(std::string(decoded->begin(),decoded->end()));}catch(const std::invalid_argument&){fail(1,"monitor token limit");return;}
        std::string output;
        if(query==std::vector<std::string>{"rsp","last-refusal"})output=refusal.empty()?"No refusal recorded.\n":refusal+"\n";
        else {
            bool allowed=false;
            for(const auto& prefix:layout.get().readonly_monitor_prefixes){auto tokens=words(prefix);if(tokens.size()<=query.size() && std::equal(tokens.begin(),tokens.end(),query.begin()))allowed=true;}
            if(!allowed){fail(3,"undeclared read-only monitor query");return;}
            auto result=backend.monitor(stop->state,query);if(auto e=std::get_if<error>(&result)){fail(*e);return;}output=std::get<std::string>(result);
        }
        if(output.size()>packet_limit){fail(6,"monitor output limit");return;}
        for(std::size_t offset=0;offset<output.size();offset+=(packet_limit-1)/2) {
            auto chunk=output.substr(offset,(packet_limit-1)/2);reply("O"+hex(bytes(chunk.begin(),chunk.end())));
        }
        reply("OK");
    }
    void dispatch(const std::string& p) {
        if(p.empty()){reply("");return;}
        if(p=="qSupported" || starts(p,"qSupported:")) {
            client_hw=p.find("hwbreak+")!=std::string::npos;client_sw=p.find("swbreak+")!=std::string::npos;
            std::string features="PacketSize=1000;QStartNoAckMode+;qXfer:features:read+;qXfer:memory-map:read+";
            if(layout.get().operations.execute_points)features+=";hwbreak+";
            if(layout.get().operations.software_points)features+=";swbreak+";
            reply(features);return;
        }
        if(p=="QStartNoAckMode"){reply("OK");no_ack=true;unacked.clear();flush();return;}
        if(p=="?") {
            auto result=backend.inspect();if(auto e=std::get_if<error>(&result)){fail(*e);return;}
            stop=std::get<stop_record>(result);send_stop();return;
        }
        if(p=="qfThreadInfo") {std::string out="m";for(const auto& h:layout.get().harts){if(out.size()>1)out+=',';out+=hx(h.id);}reply(out);return;}
        if(p=="qsThreadInfo"){reply("l");return;}
        if(p=="qC"){reply("QC"+hx(stop?stop->hart:general));return;}
        if(p[0]=='H' || p[0]=='T') {
            if(p[0]=='H' && (p.size()<3 || (p[1]!='g' && p[1]!='c'))){fail(1,"hart selector");return;}
            const auto selector=std::string_view(p).substr(p[0]=='H'?2:1);
            if(p[0]=='H' && p[1]=='c' && selector=="-1"){all_execution=true;reply("OK");return;}
            if(selector=="-1"){fail(2,"ambiguous hart selector");return;}
            std::uint64_t id;if(!number(selector,id)){fail(1,"hart ID syntax");return;}
            if(p[0]=='H' && !id)id=stop?stop->hart:layout.get().harts.front().id;
            if(!layout.has_hart(id)){fail(2,"unknown hart");return;}
            if(p[0]=='H'){if(p[1]=='g')general=id;else {execution=id;all_execution=false;}}
            reply("OK");return;
        }
        if(starts(p,"qXfer:features:read:")||starts(p,"qXfer:memory-map:read:")){xfer(p);return;}
        if(starts(p,"qRcmd,")){monitor(p);return;}
        if(p[0]=='g'||p[0]=='G'||p[0]=='p'||p[0]=='P'){registers(p);return;}
        if(p[0]=='m'||p[0]=='M'||p[0]=='X'){memory(p);return;}
        if(p[0]=='Z'||p[0]=='z'){points(p);return;}
        if(p=="vCont?"){reply("vCont;c;s");return;}
        if(p[0]=='c'||p[0]=='s'||starts(p,"vCont;")){run_packet(p);return;}
        if(p=="D" || p=="D;1") {
            if(!ready() || !cleanup())return;
            if(!stop->terminal) {
                std::vector<run_action> actions;for(const auto& h:layout.get().harts)actions.push_back({h.id,run_kind::continue_run,{}});
                auto result=backend.resume(stop->state,actions);if(auto e=std::get_if<error>(&result)){fail(*e);return;}running=true;
            }
            reply("OK");cleaned=true;close=close_reason::detached;lifecycle(close);return;
        }
        if(p=="k"){
            close=close_reason::killed;
            if(running)backend.request_halt_all();
            else cleaned=cleanup();
            lifecycle(close);
            return;
        }
        if(starts(p,"qRcmd") || starts(p,"vCont") || starts(p,"QStartNoAckMode") || p[0]=='D' || p[0]=='k'){fail(1,"malformed supported packet");return;}
        reply("");
    }
    void feed(std::string_view input) {
        for(const auto& event:decoder.feed(input)) {
            if(event.kind==wire_kind::acknowledge){if(!no_ack){unacked.clear();flush();}continue;}
            if(event.kind==wire_kind::negative_acknowledge){if(!no_ack && !unacked.empty())append(unacked);continue;}
            if(close!=close_reason::active)continue;
            if(event.kind==wire_kind::interrupt){if(running)backend.request_halt_all();continue;}
            if(event.kind==wire_kind::invalid){if(!no_ack)append("-");continue;}
            if(event.kind!=wire_kind::packet)continue;
            if(!no_ack)append("+");
            if(!no_ack && !unacked.empty() && event.data==last_request){append(unacked);continue;}
            if(!no_ack && !unacked.empty()){unacked.clear();flush();}
            last_request=event.data;dispatch(event.data);
        }
    }
};
session::session(target& t,std::function<void(close_reason)> lifecycle):impl_(std::make_unique<impl>(t,std::move(lifecycle))) {}
session::~session()=default;
void session::feed(std::string_view input) {impl_->feed(input);}
std::string session::take_output() {std::string out;out.swap(impl_->wire);return out;}
bool session::output_pending() const {
    const auto& s=*impl_;
    return !s.wire.empty() || !s.unacked.empty() || !s.pending.empty();
}
void session::stopped(const stop_record& state) {
    auto& s=*impl_;
    if(!s.layout.has_hart(state.hart))throw std::invalid_argument("stop from undeclared hart");
    if(s.stop && same(s.stop->state,state.state))return;
    s.stop=state;s.running=false;s.pending_run.clear();
    if(s.all_execution)s.execution=state.hart;
    if(s.close==close_reason::lost || s.close==close_reason::killed){s.cleaned=s.cleanup();return;}
    if(s.close==close_reason::active)s.send_stop();
}
void session::connection_lost() {
    auto& s=*impl_;if(s.close!=close_reason::active)return;
    s.close=close_reason::lost;s.pending.clear();s.unacked.clear();s.wire.clear();
    if(s.running)s.backend.request_halt_all();
    s.cleaned=!s.running && s.cleanup();
    s.lifecycle(s.close);
}
close_reason session::closing() const {return impl_->close;}
bool session::cleanup_complete() const {return impl_->cleaned;}
const std::string& session::last_refusal() const {return impl_->refusal;}
}
