// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : selection.hpp
// Created     : 2026-11-27
// Description : Construction-time selection between Verilated model and student views.
// =============================================================================
#pragma once
#include <kalam/adapters/sdk.hpp>
#include <stdexcept>
#include <string>

namespace kalam::rtl {
// Selection happens while the SystemC hierarchy is constructed, before any
// scheduled process. Native --sc models bind directly to the parent's ports.
class selected_module : public sc_core::sc_module {
public:
    cci::cci_param<std::string> view{"view", "model", "RTL source view: model or student"};

    selected_module(sc_core::sc_module_name name, bool model_available, bool student_available)
        : sc_module(name) {
        kalam::adapters::require_admitted_runtime();
        const auto selected = view.get_value();
        if (selected != "model" && selected != "student")
            throw std::invalid_argument("UNKNOWN_RTL_VIEW: " + std::string(view.name()) + " = " + selected);
        if ((selected == "model" && !model_available) || (selected == "student" && !student_available))
            throw std::invalid_argument("MISSING_RTL_SOURCE: " + std::string(view.name()) + " = " + selected);
        view.add_metadata("range", cci::cci_value("model|student"));
        view.add_metadata("rungs", cci::cci_value("rtl"));
        view.lock();
    }

private:
    void end_of_elaboration() override {
        const std::string prefix = std::string(name()) + ".";
        for (const auto& preset : cci::cci_get_broker().get_unconsumed_preset_values())
            if (preset.first.compare(0, prefix.size(), prefix) == 0)
                throw std::invalid_argument("UNKNOWN_RTL_PARAMETER: " + preset.first);
    }
};
}
