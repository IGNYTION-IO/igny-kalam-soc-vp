// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : session.hpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol session component.
// =============================================================================
#pragma once
#include "schema.hpp"
#include <functional>
#include <memory>
#include <string_view>
namespace riscv::debug {
enum class close_reason { active, detached, killed, lost };
// feed/stopped/connection_lost/take_output run on the target's owner executor.
// A network worker may queue byte batches there; it must never call target methods.
class session final: public stop_sink {
public:
    explicit session(target&, std::function<void(close_reason)> lifecycle);
    ~session();
    session(const session&)=delete;
    session& operator=(const session&)=delete;
    void feed(std::string_view);
    std::string take_output();
    bool output_pending() const;
    void stopped(const stop_record&) override;
    void connection_lost();
    close_reason closing() const;
    bool cleanup_complete() const;
    const std::string& last_refusal() const;
private:
    class impl;
    std::unique_ptr<impl> impl_;
};
}
