// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : regdoc.hpp
// Created     : 2026-11-14
// Description : Render a register bank's datasheet table from its descriptors.
// =============================================================================
// Renders a register bank's datasheet table from describe(), so no datasheet copies it by hand.
#pragma once
#include <kalam/regs/bank.hpp>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace kalam::test {

inline const char* access_name(regs::access a) {
    switch (a) {
    case regs::access::rw: return "RW";
    case regs::access::ro: return "RO";
    case regs::access::wo: return "WO";
    case regs::access::mixed: return "mixed";
    case regs::access::w1c: return "W1C";
    }
    return "?";
}

inline std::string render_registers(const regs::bank_desc& d) {
    std::ostringstream o;
    char buf[64];
    std::snprintf(buf, sizeof buf, "0x%08X", d.base);
    o << "Instance `" << d.instance << "`, base " << buf << ", window " << d.window_bytes
      << " bytes. Generated from the register bank; do not edit by hand.\n\n";
    o << "| Offset | Register | Access | Reset | Fields | References |\n";
    o << "| --- | --- | --- | --- | --- | --- |\n";
    for (std::size_t i = 0; i < d.count; ++i) {
        const auto& r = d.registers[i];
        o << "| ";
        std::snprintf(buf, sizeof buf, "0x%02X", r.offset);
        o << buf << " | " << r.name << " | " << access_name(r.mode) << " | ";
        if (r.reset_type == regs::reset_kind::specified) {
            std::snprintf(buf, sizeof buf, "0x%08X", r.reset_value);
            o << buf;
        } else if (r.reset_type == regs::reset_kind::not_storage) {
            o << "none (no storage)";
        } else {
            o << "unspecified";
        }
        o << " | ";
        for (std::size_t f = 0; f < r.field_count; ++f) {
            const auto& fd = r.fields[f];
            if (f) o << ", ";
            std::snprintf(buf, sizeof buf, "%s[%u:%u] %s", fd.name, fd.lsb + fd.width - 1, fd.lsb,
                          access_name(fd.mode));
            o << buf;
        }
        std::string refs = r.references ? r.references : "";
        for (auto& c : refs)
            if (c == '|') c = ',';
        o << " | " << refs << " |\n";
    }
    return o.str();
}

// The text between the begin and end markers of a datasheet, or "" if either is missing.
inline std::string datasheet_section(const std::string& path, const std::string& name) {
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string s = ss.str();
    const std::string b = "<!-- " + name + ":begin -->\n", e = "<!-- " + name + ":end -->";
    const auto i = s.find(b), j = s.find(e);
    if (i == std::string::npos || j == std::string::npos || j < i) return "";
    return s.substr(i + b.size(), j - i - b.size());
}

} // namespace kalam::test
