// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : transport_test.cpp
// Created     : 2026-11-30
// Description : RISC-V remote protocol transport test component.
// =============================================================================
#include "riscv/debug/tcp.hpp"
#include <iostream>
#include <stdexcept>
int main() {
    try {
        riscv::debug::tcp_transport listener;
        if(!listener.port())throw std::runtime_error("port zero must report actual OS-assigned endpoint");
        if(listener.local_endpoint().address!="127.0.0.1")throw std::runtime_error("actual socket must be bound only to loopback");
        bool collision=false;try {riscv::debug::tcp_transport duplicate({"127.0.0.1",listener.port()});}catch(const std::exception&){collision=true;}
        if(!collision)throw std::runtime_error("fixed-port collision must fail without fallback");
        bool remote=false;try {riscv::debug::tcp_transport exposed({"0.0.0.0",0});}catch(const std::invalid_argument&){remote=true;}
        if(!remote)throw std::runtime_error("non-loopback bind must be refused");
        std::cout<<"TRANSPORT_PASS\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
