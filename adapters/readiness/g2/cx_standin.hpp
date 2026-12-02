// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : cx_standin.hpp
// Created     : 2026-11-13
// Description : Readiness stand-in for a cycle-exact SystemC block.
// =============================================================================
#pragma once

#include <systemc>

// Private readiness stand-in. No production IP ownership or CCI API is claimed.
class CxStandin final : public sc_core::sc_module {
public:
    sc_core::sc_in<bool> clk_i{"clk_i"};
    sc_core::sc_in<bool> rst_ni{"rst_ni"};
    sc_core::sc_in<bool> enable_i{"enable_i"};
    sc_core::sc_out<sc_dt::sc_uint<8>> value_o{"value_o"};

    CxStandin(sc_core::sc_module_name name, bool inject_mismatch)
        : sc_module(name), inject_mismatch_(inject_mismatch) {
        SC_METHOD(tick);
        sensitive << clk_i.pos();
        dont_initialize();
    }

private:
    unsigned value_ = 0;
    bool inject_mismatch_;
    bool injected_ = false;

    void tick() {
        if (!rst_ni.read()) {
            value_ = 0;
        } else if (enable_i.read()) {
            value_ = (value_ + 1U) & 255U;
            if (inject_mismatch_ && !injected_ && value_ == 7U) {
                value_ = 8U;
                injected_ = true;
            }
        }
        value_o.write(value_);
    }
};
