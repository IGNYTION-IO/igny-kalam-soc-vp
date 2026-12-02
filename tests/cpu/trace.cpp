// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : trace.cpp
// Created     : 2026-11-13
// Description : Test-only RAM and fetch fixture for CPU traces.
// =============================================================================
// Test-only RAM and fetch fixture. Production composition consumes the IP library.
#include <kalam/cpu/iss.hpp>
#include <array>
#include <iomanip>
#include <iostream>
#include <vector>
#include <stdexcept>
using namespace kalam::cpu;

int main() {
    try {
        unsigned steps=0,count=0;
        if (!(std::cin >> steps >> count) || !steps || steps>1000000 || !count || count>256)
            throw std::runtime_error("invalid trace fixture dimensions");
        std::vector<std::uint32_t> program(count);
        std::array<std::uint32_t,64> ram{};
        std::cin >> std::hex;
        for (auto& word:program) if (!(std::cin>>word)) throw std::runtime_error("short program");
        for (auto& word:ram) if (!(std::cin>>word)) throw std::runtime_error("short RAM image");
        iss cpu; cpu.reset();
        std::cout << std::hex << std::setfill('0');
        for (unsigned n=0;n<steps;++n) {
            const auto pc = cpu.state().pc;
            if ((pc&3) || pc/4>=program.size()) throw std::runtime_error("fixture fetch outside program");
            const auto plan = cpu.prepare(program[pc/4]);
            const auto& m = plan.memory();
            if (m.operation!=memory_op::none && (m.address>>28)!=1)
                throw std::runtime_error("fixture access outside DMEM");
            const auto index = (m.address & 255)/4;
            const auto r = cpu.resolve(plan,m.operation==memory_op::load ? std::optional<std::uint32_t>(ram[index]) : std::nullopt);
            const auto edge = cpu.commit(r);
            if (!edge.retired || edge.halted) throw std::runtime_error("fixture unexpectedly halted");
            if (m.operation==memory_op::store) {
                for (unsigned lane=0;lane<4;++lane) if (m.byte_enables & (1u<<lane)) {
                    const auto mask=0xffu<<(lane*8);
                    ram[index]=(ram[index]&~mask)|(m.wdata&mask);
                }
            }
            std::cout << "TRACE " << std::setw(8) << cpu.state().pc;
            for (auto value:cpu.state().x) std::cout << ' ' << std::setw(8) << value;
            std::cout << '\n';
        }
        std::cout << "MEM";
        for (auto word:ram) std::cout << ' ' << std::setw(8) << word;
        std::cout << '\n';
        return 0;
    } catch(const std::exception& error) {
        std::cerr << "TRACE_FIXTURE_ERROR " << error.what() << '\n';
        return 1;
    }
}
