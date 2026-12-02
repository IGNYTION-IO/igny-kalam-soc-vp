// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : synthetic_server.cpp
// Created     : 2026-11-30
// Description : RISC-V remote protocol synthetic server component.
// =============================================================================
#include "riscv/debug/session.hpp"
#include "riscv/debug/tcp.hpp"
#include "synthetic.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
using namespace riscv::debug;
namespace {
std::string hex(std::string_view bytes) {
    constexpr char digits[]="0123456789abcdef";std::string out;
    for(unsigned char b:bytes){out+=digits[b>>4];out+=digits[b&15];}return out;
}
void report(const test::synthetic& t,const std::string& path,close_reason reason,unsigned connections) {
    if(path.empty())return;
    std::ofstream out(path);
    out<<"{\"pc\":"<<test::integer(t.regs.at(t.state.hart).at(32))<<",\"effects\":"<<t.effects<<",\"sentinels\":"<<t.sentinels<<",\"exits\":"<<t.exits<<",\"resumes\":"<<t.resumes<<",\"memory_writes\":"<<t.memory_writes<<",\"register_writes\":"<<t.register_writes<<",\"halt_requests\":"<<t.halt_requests<<",\"terminal\":"<<(t.state.terminal?"true":"false")<<",\"closing\":"<<static_cast<int>(reason)<<",\"connections\":"<<connections<<",\"executed\":[";
    bool first=true;for(auto pc:t.executed){if(!first)out<<',';out<<pc;first=false;}
    out<<"],\"points\":"<<t.points.size()<<",\"registers\":{";first=true;
    for(const auto& r:t.regs.at(1)){if(!first)out<<',';first=false;out<<'"'<<r.first<<"\":"<<test::integer(r.second);}
    out<<"}}\n";if(!out)throw std::runtime_error("state output failed");
}
}
int main(int argc,char** argv) {
    try {
        test::options options;std::string state_path,log_path;unsigned timeout=30;std::uint16_t port=0;
        for(int i=1;i<argc;++i) {
            std::string argument=argv[i];
            auto value=[&](){if(++i==argc)throw std::invalid_argument("missing option value");return std::string(argv[i]);};
            if(argument=="--gprs")options.gprs=std::stoul(value());
            else if(argument=="--xlen")options.xlen=std::stoul(value());
            else if(argument=="--fp")options.fp=std::stoul(value());
            else if(argument=="--two-harts")options.two_harts=true;
            else if(argument=="--omit-map")options.omitted_map=true;
            else if(argument=="--unreadable")options.unreadable=true;
            else if(argument=="--legacy-watch")options.legacy_watch=true;
            else if(argument=="--postcommit")options.postcommit=true;
            else if(argument=="--read")options.read=true;
            else if(argument=="--exit")options.exit=true;
            else if(argument=="--unchanged")options.unchanged=true;
            else if(argument=="--idle")options.idle=true;
            else if(argument=="--no-patch")options.no_patch=true;
            else if(argument=="--address")options.access_address=std::stoull(value(),nullptr,16);
            else if(argument=="--state")state_path=value();
            else if(argument=="--log")log_path=value();
            else if(argument=="--timeout")timeout=std::stoul(value());
            else if(argument=="--port"){auto p=std::stoul(value());if(p>65535)throw std::invalid_argument("port range");port=static_cast<std::uint16_t>(p);}
            else throw std::invalid_argument("unknown option");
        }
        if(options.access_address>0xffc || timeout>120)throw std::invalid_argument("fixture bounds");
        test::synthetic target(options);tcp_transport transport({"127.0.0.1",port});
        std::unique_ptr<session> connection;std::ofstream log;
        if(!log_path.empty())log.open(log_path);
        std::size_t logged=0;unsigned connections=0;close_reason reason=close_reason::active;
        auto record=[&](const char* direction,const std::string& bytes){if(log.is_open() && !bytes.empty()){logged+=bytes.size();if(logged>1024*1024)throw std::length_error("fixture transcript limit");log<<direction<<' '<<hex(bytes)<<'\n';log.flush();}};
        std::cout<<transport.local_endpoint().address<<':'<<transport.port()<<std::endl;
        auto lose_client=[&](){connection->connection_lost();transport.close_client();};
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(timeout);
        while(std::chrono::steady_clock::now()<deadline) {
            if(!connection || (connection->closing()==close_reason::lost && connection->cleanup_complete())) {
                if(transport.accept_client()) {
                    connection=std::make_unique<session>(target,[&](auto r){reason=r;});target.sink=connection.get();++connections;
                }
            }else transport.accept_client(); // Refuse a second simultaneous client.
            if(connection && transport.connected()) {
                auto received=transport.receive();record("RX",received.data);
                if(received.closed)connection->connection_lost();
                else if(!received.data.empty()) {
                    try {connection->feed(received.data);}
                    catch(const std::length_error& error) {
                        std::cerr<<"connection capacity: "<<error.what()<<'\n';
                        lose_client();
                    }
                }
            }
            if(connection)target.tick();
            if(connection && transport.connected()) {
                auto output=connection->take_output();record("TX",output);
                try {
                    transport.queue(output);
                    if(!transport.flush())lose_client();
                }catch(const std::length_error& error) {
                    std::cerr<<"connection capacity: "<<error.what()<<'\n';
                    lose_client();
                }
            }
            if(connection && connection->closing()!=close_reason::active && connection->closing()!=close_reason::lost && !transport.output_pending())break;
            if(target.state.terminal && !transport.output_pending())break;
            transport.wait(1);
        }
        report(target,state_path,reason,connections);
        if(std::chrono::steady_clock::now()>=deadline)throw std::runtime_error("fixture deadline expired");
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
