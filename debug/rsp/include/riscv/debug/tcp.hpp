// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : tcp.hpp
// Created     : 2026-11-30
// Description : RISC-V remote protocol tcp component.
// =============================================================================
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
namespace riscv::debug {
struct endpoint {std::string address="127.0.0.1";std::uint16_t port=0;};
struct received {std::string data;bool closed=false;};
// Replaceable Linux transport. It knows bytes and sockets, never a debug target.
// All methods belong to one I/O executor. The owner decides how to queue bytes
// between that executor and session; no transport method advances a target.
class tcp_transport {
public:
    explicit tcp_transport(endpoint={});
    ~tcp_transport();
    tcp_transport(const tcp_transport&)=delete;
    tcp_transport& operator=(const tcp_transport&)=delete;
    std::uint16_t port() const {return port_;}
    endpoint local_endpoint() const {return {address_,port_};}
    bool accept_client();
    bool connected() const {return client_>=0;}
    received receive();
    void queue(std::string_view);
    bool flush();
    bool output_pending() const {return !output_.empty();}
    void wait(unsigned milliseconds) const;
    void close_client();
private:
    int listener_=-1,client_=-1;
    std::uint16_t port_=0;
    std::string address_;
    std::string output_;
};
}
