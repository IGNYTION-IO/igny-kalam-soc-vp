// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : schema.hpp
// Created     : 2026-11-29
// Description : RISC-V remote protocol schema component.
// =============================================================================
#pragma once
#include "target.hpp"
#include <string>
namespace riscv::debug {
// Owns a validated immutable description. Wire order is ascending regnum.
class schema {
public:
    explicit schema(description);
    const description& get() const { return description_; }
    const std::vector<reg_desc>& registers() const { return description_.harts.front().registers; }
    const reg_desc* find_register(std::uint32_t) const;
    bool has_hart(hart_id) const;
    std::size_t register_bytes() const { return register_bytes_; }
    std::string target_xml() const;
    std::string memory_xml() const;
private:
    description description_;
    std::size_t register_bytes_=0;
};
}
