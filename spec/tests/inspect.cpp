// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : inspect.cpp
// Created     : 2026-11-13
// Description : Emit compiled descriptors for comparison with the Python oracle.
// =============================================================================
// Emit the compiled descriptors for comparison with the independent Python oracle.
#include <kalam/regs/generated/banks.hpp>
#include <iostream>
using namespace kalam::regs;
int main() {
    for (const auto* bank : {&generated::soc_gpio0, &generated::soc_cnt0, &generated::soc_spim0,
                            &generated::soc_spis0, &generated::soc_i2cm0, &generated::soc_i2cs0,
                            &generated::soc_simctl0}) {
        for (std::size_t i = 0; i < bank->count; ++i) {
            const auto& r = bank->registers[i];
            std::cout << bank->instance << ' ' << r.name << ' ' << bank->base+r.offset << ' '
                      << unsigned(r.mode) << ' ' << unsigned(r.reset_type) << ' ' << r.reset_value << ' '
                      << r.readable_mask << ' ' << r.writable_mask << ' ' << r.w1c_mask << '\n';
            for (std::size_t j = 0; j < r.field_count; ++j) {
                const auto& f = r.fields[j];
                std::cout << "field " << f.name << ' ' << f.lsb << ' ' << f.width << ' '
                          << unsigned(f.mode) << '\n';
            }
        }
    }
}
