// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : tcp.cpp
// Created     : 2026-11-30
// Description : RISC-V remote protocol tcp component.
// =============================================================================
#include "riscv/debug/tcp.hpp"
#include "riscv/debug/frame.hpp"
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <stdexcept>
#include <system_error>
#include <sys/socket.h>
#include <unistd.h>
namespace riscv::debug {
namespace {
[[noreturn]] void io_error(const char* operation){throw std::system_error(errno,std::generic_category(),operation);}
void nonblocking(int fd) {
    int flags=::fcntl(fd,F_GETFL);if(flags<0 || ::fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0 || ::fcntl(fd,F_SETFD,FD_CLOEXEC)<0)io_error("socket flags");
}
}
tcp_transport::tcp_transport(endpoint address) {
    if(address.address!="127.0.0.1")throw std::invalid_argument("only IPv4 loopback is admitted");
    listener_=::socket(AF_INET,SOCK_STREAM,0);if(listener_<0)io_error("socket");
    try {
        nonblocking(listener_);
        const int reuse = 1;
        if (::setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse) != 0)
            io_error("setsockopt SO_REUSEADDR");
        sockaddr_in bound{};bound.sin_family=AF_INET;bound.sin_port=htons(address.port);bound.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        if(::bind(listener_,reinterpret_cast<sockaddr*>(&bound),sizeof bound)<0)io_error("bind");
        if(::listen(listener_,1)<0)io_error("listen");
        socklen_t length=sizeof bound;
        if(::getsockname(listener_,reinterpret_cast<sockaddr*>(&bound),&length)<0)io_error("getsockname");
        port_=ntohs(bound.sin_port);
        char address[INET_ADDRSTRLEN];
        if(!::inet_ntop(AF_INET,&bound.sin_addr,address,sizeof address))io_error("inet_ntop");
        address_=address;
    }catch(...){::close(listener_);listener_=-1;throw;}
}
tcp_transport::~tcp_transport(){close_client();if(listener_>=0)::close(listener_);}
bool tcp_transport::accept_client() {
    int incoming;
    do {incoming=::accept(listener_,nullptr,nullptr);}while(incoming<0 && errno==EINTR);
    if(incoming<0){if(errno==EAGAIN || errno==EWOULDBLOCK)return false;io_error("accept");}
    if(client_>=0){::close(incoming);return false;}
    try{nonblocking(incoming);}catch(...){::close(incoming);throw;}
    client_=incoming;return true;
}
received tcp_transport::receive() {
    if(client_<0)return {{},true};
    char buffer[packet_limit];ssize_t count;
    do {count=::recv(client_,buffer,sizeof buffer,0);}while(count<0 && errno==EINTR);
    if(count>0)return {std::string(buffer,static_cast<std::size_t>(count)),false};
    if(count<0 && (errno==EAGAIN || errno==EWOULDBLOCK))return {};
    if(count<0 && errno!=ECONNRESET)io_error("receive");
    close_client();return {{},true};
}
void tcp_transport::queue(std::string_view data) {
    if(client_<0)throw std::logic_error("no connected client");
    if(output_.size()+data.size()>(packet_limit+4)*8)throw std::length_error("socket output limit");
    output_.append(data);
}
bool tcp_transport::flush() {
    while(client_>=0 && !output_.empty()) {
        auto count=::send(client_,output_.data(),output_.size(),MSG_NOSIGNAL);
        if(count<0 && errno==EINTR)continue;
        if(count<0 && (errno==EAGAIN || errno==EWOULDBLOCK))return true;
        if(count<=0){close_client();return false;}
        output_.erase(0,static_cast<std::size_t>(count));
    }
    return client_>=0;
}
void tcp_transport::wait(unsigned milliseconds) const {
    if(milliseconds>1000)throw std::invalid_argument("I/O wait exceeds bound");
    pollfd sockets[]={{listener_,POLLIN,0},{client_,static_cast<short>(POLLIN|(output_.empty()?0:POLLOUT)),0}};
    int result;
    do {result=::poll(sockets,client_>=0?2:1,static_cast<int>(milliseconds));}while(result<0 && errno==EINTR);
    if(result<0)io_error("poll");
}
void tcp_transport::close_client(){if(client_>=0)::close(client_);client_=-1;output_.clear();}
}
