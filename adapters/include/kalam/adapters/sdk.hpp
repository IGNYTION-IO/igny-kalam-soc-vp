// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : sdk.hpp
// Created     : 2026-11-14
// Description : Guard that a consumer runs on the pinned SystemC/CCI runtime.
// =============================================================================
#pragma once
#include <systemc>
#include <cci_configuration>
#include <filesystem>
#include <link.h>
#include <map>
#include <stdexcept>
#include <string>

namespace kalam::adapters {
// Production consumer guard. The delivered G1 executable remains a standalone probe.
inline void require_admitted_runtime() {
    static_assert(SC_VERSION_MAJOR == 3 && SC_VERSION_MINOR == 0 && SC_VERSION_PATCH == 2);
    static_assert(CCI_VERSION_MAJOR == 1 && CCI_VERSION_MINOR == 0 && CCI_VERSION_PATCH == 2);
    namespace fs = std::filesystem;
    struct loaded { std::map<std::string, fs::path> paths; bool duplicate = false; } libraries;
    dl_iterate_phdr([](dl_phdr_info* info, std::size_t, void* context) {
        auto& found = *static_cast<loaded*>(context);
        const auto filename = fs::path(info->dlpi_name).filename().string();
        const char* kind = filename.rfind("libsystemc", 0) == 0 ? "systemc" : filename.rfind("libcci", 0) == 0 ? "cci" : nullptr;
        if (kind) {
            std::error_code error;
            const auto path = fs::canonical(info->dlpi_name, error);
            if (error || !found.paths.emplace(kind, path).second) found.duplicate = true;
        }
        return 0;
    }, &libraries);
    const auto sdk = fs::canonical(KALAM_EXPECTED_SDK);
    const std::map<std::string, fs::path> expected{
        {"systemc", fs::canonical(sdk / "lib/libsystemc.so.3.0.2")},
        {"cci", fs::canonical(sdk / "lib/libcci.so.1.0.2")}};
    if (libraries.duplicate || libraries.paths != expected)
        throw std::runtime_error("KALAM_RUNTIME_LIBRARY_REFUSED: loaded kernel/CCI differs from the pinned SDK");
    if (std::string(SC_VERSION) != "3.0.2-Accellera" || std::string(CCI_VERSION) != "1.0.2-Accellera" ||
        sc_core::sc_version_major != 3 || sc_core::sc_version_minor != 0 || sc_core::sc_version_patch != 2)
        throw std::runtime_error("KALAM_RUNTIME_VERSION_REFUSED");
}
}
