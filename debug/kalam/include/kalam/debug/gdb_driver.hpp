// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : gdb_driver.hpp
// Created     : 2026-12-05
// Description : Optional GDB composition for a runner-owned platform session.
// =============================================================================
#pragma once

#include <kalam/platform/debug_session.hpp>
#include <functional>
#include <iosfwd>
#include <memory>
#include <stdexcept>

namespace kalam::debug {
class gdb_startup_refused : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class gdb_driver {
public:
    // Called once with the bound endpoint, when the server listens at the attach stop and a debugger
    // can connect. It may throw gdb_startup_refused, which run() passes on.
    using ready_callback = std::function<void(const platform::debug_endpoint&)>;

    gdb_driver();
    ~gdb_driver();
    bool enabled() const noexcept;
    platform::debug_session_plan configure(platform::debug_session_plan plan) const;
    platform::debug_session_report run(platform::debug_session& session,
                                       std::ostream& diagnostics, const ready_callback& ready);

private:
    struct implementation;
    std::unique_ptr<implementation> impl_;
};
}
