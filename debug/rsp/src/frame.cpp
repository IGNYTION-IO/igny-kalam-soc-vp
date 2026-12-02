// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : frame.cpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol frame component.
// =============================================================================
#include "riscv/debug/frame.hpp"
#include <stdexcept>
namespace riscv::debug {
namespace {
int digit(unsigned char c) {
    if(c>='0' && c<='9') return c-'0';
    if(c>='a' && c<='f') return c-'a'+10;
    if(c>='A' && c<='F') return c-'A'+10;
    return -1;
}
constexpr char hex[]="0123456789abcdef";
}
std::vector<wire_event> frame_decoder::feed(std::string_view input) {
    if(input.size()>packet_limit*16) throw std::length_error("wire input batch too large");
    std::vector<wire_event> events;
    for(unsigned char c: input) {
        if(phase_==phase::idle) {
            if(c=='$') { reset(); phase_=phase::data; }
            else if(c=='+') events.push_back({wire_kind::acknowledge,{}});
            else if(c=='-') events.push_back({wire_kind::negative_acknowledge,{}});
            else if(c==3) events.push_back({wire_kind::interrupt,{}});
            continue;
        }
        if(phase_==phase::data) {
            if(c=='$' && !escaped_) {
                events.push_back({wire_kind::invalid,{}}); reset(); phase_=phase::data;
            } else if(c=='#' && !escaped_) phase_=phase::high;
            else {
                sum_=(sum_+c)&255;
                if(data_.size()<packet_limit) data_.push_back(static_cast<char>(c));
                else overflow_=true;
                if(escaped_) escaped_=false;
                else if(c=='}') escaped_=true;
            }
            continue;
        }
        const int n=digit(c);
        if(n<0) { events.push_back({wire_kind::invalid,{}}); reset(); continue; }
        if(phase_==phase::high) { received_=static_cast<unsigned>(n)*16; phase_=phase::low; continue; }
        received_+=static_cast<unsigned>(n);
        if(overflow_ || received_!=sum_) events.push_back({wire_kind::invalid,{}});
        else {
            std::string decoded;
            for(std::size_t i=0;i<data_.size();++i) {
                auto b=static_cast<unsigned char>(data_[i]);
                if(b=='}') b=static_cast<unsigned char>(data_[++i])^0x20;
                decoded.push_back(static_cast<char>(b));
            }
            events.push_back({wire_kind::packet,std::move(decoded)});
        }
        reset();
    }
    return events;
}
void frame_decoder::reset() {
    phase_=phase::idle; data_.clear(); sum_=received_=0; escaped_=overflow_=false;
}
std::string encode_frame(std::string_view payload) {
    std::string encoded;
    unsigned sum=0;
    for(unsigned char c: payload) {
        if(c=='#' || c=='$' || c=='}' || c=='*') { encoded.push_back('}'); sum+=125; c^=0x20; }
        encoded.push_back(static_cast<char>(c)); sum+=c;
        if(encoded.size()>packet_limit) throw std::length_error("encoded packet exceeds limit");
    }
    return "$"+encoded+"#"+hex[(sum>>4)&15]+hex[sum&15];
}
}
