// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : permissive.hpp
// Created     : 2026-11-30
// Description : Count every target call without duplicating protocol refusals.
// =============================================================================
#pragma once
#include "description.hpp"
namespace test {
// Deliberately permits the operations whose admission belongs to the protocol.
// Counters advance at method entry, including any otherwise-invalid request.
class permissive_target final: public riscv::debug::target {
public:
    using token = riscv::debug::token;
    using hart_id = riscv::debug::hart_id;
    using bytes = riscv::debug::bytes;
    template<class T> using result = riscv::debug::result<T>;
    struct counts {
        unsigned inspect=0,register_read=0,register_write=0,memory_read=0,
                 memory_write=0,point=0,resume=0,halt=0,monitor=0;
    };
    riscv::debug::description desc=test::describe();
    riscv::debug::stop_record state{{1,1,0},1,riscv::debug::stop_kind::attach,
                                    5,false,std::nullopt,std::nullopt,{}};
    mutable counts calls;
    const riscv::debug::description& describe() const override {return desc;}
    result<riscv::debug::stop_record> inspect() const override {
        ++calls.inspect;return state;
    }
    result<std::vector<riscv::debug::reg_value>> read_registers(token,hart_id,
            const std::vector<std::uint32_t>& numbers) const override {
        ++calls.register_read;
        std::vector<riscv::debug::reg_value> values;
        for(auto n:numbers)values.push_back({n,bytes(4,0)});
        return values;
    }
    result<token> write_registers(token,hart_id,
            const std::vector<riscv::debug::reg_value>&) override {
        ++calls.register_write;return state.state;
    }
    result<bytes> read_memory(token,hart_id,std::uint64_t,std::size_t length) const override {
        ++calls.memory_read;return bytes(length,0x5a);
    }
    result<token> write_memory(token,hart_id,std::uint64_t,const bytes&) override {
        ++calls.memory_write;return state.state;
    }
    result<token> change_point(token,hart_id,riscv::debug::point,bool) override {
        ++calls.point;return state.state;
    }
    result<riscv::debug::accepted> resume(token,
            const std::vector<riscv::debug::run_action>&) override {
        ++calls.resume;return riscv::debug::accepted{};
    }
    void request_halt_all() noexcept override {++calls.halt;}
    result<std::string> monitor(token,const std::vector<std::string>&) const override {
        ++calls.monitor;return std::string("accepted\n");
    }
};
}
