// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : binding.hpp
// Created     : 2026-12-01
// Description : Owner-thread bridge between the CPU gate and the remote protocol.
// =============================================================================
#pragma once

#include <riscv/debug/target.hpp>

namespace kalam::platform { class decoded_platform; }

namespace kalam::debug {
class binding final : public riscv::debug::target {
public:
    binding(platform::decoded_platform&, bool stop_on_attach);
    ~binding() override = default;
    binding(const binding&) = delete;
    binding& operator=(const binding&) = delete;

    // Only the owner may advance the kernel. A returned stop stays parked until resume.
    std::optional<riscv::debug::stop_record> advance();

    const riscv::debug::description& describe() const override;
    riscv::debug::result<riscv::debug::stop_record> inspect() const override;
    riscv::debug::result<std::vector<riscv::debug::reg_value>> read_registers(
        riscv::debug::token, riscv::debug::hart_id, const std::vector<std::uint32_t>&) const override;
    riscv::debug::result<riscv::debug::token> write_registers(
        riscv::debug::token, riscv::debug::hart_id, const std::vector<riscv::debug::reg_value>&) override;
    riscv::debug::result<riscv::debug::bytes> read_memory(
        riscv::debug::token, riscv::debug::hart_id, std::uint64_t, std::size_t) const override;
    riscv::debug::result<riscv::debug::token> write_memory(
        riscv::debug::token, riscv::debug::hart_id, std::uint64_t, const riscv::debug::bytes&) override;
    riscv::debug::result<riscv::debug::token> change_point(
        riscv::debug::token, riscv::debug::hart_id, riscv::debug::point, bool) override;
    riscv::debug::result<riscv::debug::accepted> resume(
        riscv::debug::token, const std::vector<riscv::debug::run_action>&) override;
    void request_halt_all() noexcept override;
    riscv::debug::result<std::string> monitor(
        riscv::debug::token, const std::vector<std::string>&) const override;
private:
    riscv::debug::stop_record validate_watch_stop(riscv::debug::stop_record);
    platform::decoded_platform& soc_;
    riscv::debug::description description_;
    std::vector<riscv::debug::point> value_watches_;
    std::optional<riscv::debug::stop_record> access_failure_;
};
}
