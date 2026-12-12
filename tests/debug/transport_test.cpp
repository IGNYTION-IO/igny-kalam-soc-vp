// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : transport_test.cpp
// Created     : 2026-11-30
// Description : RISC-V remote protocol transport test component.
// =============================================================================
#include "riscv/debug/tcp.hpp"
#include <arpa/inet.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace {
void server_closes_first(riscv::debug::tcp_transport& listener) {
    const int client = ::socket(AF_INET, SOCK_STREAM, 0);
    if (client < 0) throw std::runtime_error("could not create loopback client socket");
    // The fixture owns only this descriptor. Release it even if an assertion fails.
    struct socket_guard {
        int fd;
        ~socket_guard() { ::close(fd); }
    } peer{client};
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(listener.port());
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(peer.fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0
        || !listener.accept_client())
        throw std::runtime_error("could not establish the loopback connection");
    listener.close_client();
    char byte;
    if (::recv(peer.fd, &byte, 1, 0) != 0)
        throw std::runtime_error("loopback peer did not receive server EOF");
}
}

int main() {
    try {
        auto listener = std::make_unique<riscv::debug::tcp_transport>();
        if(!listener->port())throw std::runtime_error("port zero must report actual OS-assigned endpoint");
        if(listener->local_endpoint().address!="127.0.0.1")throw std::runtime_error("actual socket must be bound only to loopback");
        bool collision=false;try {riscv::debug::tcp_transport duplicate({"127.0.0.1",listener->port()});}catch(const std::exception&){collision=true;}
        if(!collision)throw std::runtime_error("fixed-port collision must fail without fallback");
        bool remote=false;try {riscv::debug::tcp_transport exposed({"0.0.0.0",0});}catch(const std::invalid_argument&){remote=true;}
        if(!remote)throw std::runtime_error("non-loopback bind must be refused");
        const auto endpoint = listener->local_endpoint();
        server_closes_first(*listener);
        listener.reset();
        try {
            riscv::debug::tcp_transport restarted(endpoint);
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string("immediate fixed-port restart failed: ") + error.what());
        }
        std::cout<<"TRANSPORT_PASS\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
