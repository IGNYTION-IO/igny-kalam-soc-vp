// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : frame_test.cpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol frame test component.
// =============================================================================
#include "riscv/debug/frame.hpp"
#include <iostream>
#include <stdexcept>
using namespace riscv::debug;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int main() {
    try {
        check(encode_frame("g") == "$g#67", "single register-read frame must have its wire checksum");
        frame_decoder decoder;
        check(decoder.feed("$g#6").empty(), "fragment must wait for checksum");
        auto e=decoder.feed("7");
        check(e.size()==1 && e[0].kind==wire_kind::packet && e[0].data=="g", "fragmented packet");
        e=decoder.feed("$G00000000#00");
        check(e.size()==1 && e[0].kind==wire_kind::invalid, "bad checksum cannot reach dispatch");
        std::string binary="X100,5:"; binary.append("#$}*",4); binary.push_back('\3');
        e=decoder.feed(encode_frame(binary));
        check(e.size()==1 && e[0].kind==wire_kind::packet && e[0].data==binary, "binary escapes and raw in-frame control-C");
        e=decoder.feed("\3+-"+encode_frame("?")+encode_frame("g"));
        check(e.size()==5 && e[0].kind==wire_kind::interrupt && e[1].kind==wire_kind::acknowledge && e[2].kind==wire_kind::negative_acknowledge, "coalesced events");
        e=decoder.feed("$"+std::string(packet_limit+1,'a')+"#00");
        check(e.size()==1 && e[0].kind==wire_kind::invalid, "oversized frame refused");
        e=decoder.feed("$dangling}#00");
        check(e.empty(), "escaped delimiter cannot terminate frame");
        decoder.reset(); e=decoder.feed("$g#zz"+encode_frame("?"));
        check(e.size()==2 && e[0].kind==wire_kind::invalid && e[1].data=="?", "bad checksum digits recover");
        decoder.reset();e=decoder.feed("$partial"+encode_frame("g"));
        check(e.size()==2 && e[0].kind==wire_kind::invalid && e[1].kind==wire_kind::packet && e[1].data=="g", "mid-frame start restarts packet");
        bool threw=false; try { encode_frame(std::string(packet_limit,'#')); } catch(const std::length_error&) { threw=true; }
        check(threw,"encoded size includes escaping");
        std::cout << "FRAME_PASS\n";
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
