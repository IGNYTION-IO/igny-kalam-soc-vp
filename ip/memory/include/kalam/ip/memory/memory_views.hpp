// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : memory_views.hpp
// Created     : 2026-11-26
// Description : Memory untimed and loosely timed views.
// =============================================================================
// Memory timing views (UT, LT). The views own timing and the size check only; the function is in
// memory_core. The memories have no device port. The size is the chip-level soc.imem_bytes or
// soc.dmem_bytes parameter (MAP-05), owned by the platform and passed in (contract C5.1: one name
// per fact), so a memory instance has no size parameter of its own.
#pragma once
#include <kalam/ip/memory/memory_core.hpp>
#include <kalam/ip/view.hpp>

#include <string>
#include <vector>

namespace kalam::ip::memory {

struct dmem_holder {
    data_core dmem_core;
    explicit dmem_holder(std::uint32_t size_bytes) : dmem_core(size_bytes) {}
};

struct imem_holder {
    instruction_core imem_core;
    explicit imem_holder(std::uint32_t size_bytes) : imem_core(size_bytes) {}
};

namespace dmem {

// B9 on KSB: K2 admission, a store staged for its closing edge (KSB-01), the boot backdoor (R6).
class lt final : private dmem_holder, public lt_view_base {
public:
    lt(sc_core::sc_module_name name, const config_identity& identity, const control_frame& frame,
       fault_sink& faults, const sc_core::sc_time& period, std::uint32_t size_bytes);
    const data_core& functional_core() const { return dmem_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

class ut final : private dmem_holder, public ut_view_base {
public:
    ut(sc_core::sc_module_name name, const config_identity& identity, fault_sink& faults,
       std::uint32_t size_bytes);
    const data_core& functional_core() const { return dmem_core; }

private:
    void validate_params(std::vector<std::string>& why) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

} // namespace dmem

namespace imem {

// B2: the socket is the fetch port (MEM-01), not a KSB target. A fetch reads the state after edge
// c, with no admission and no side effect, so it needs the control frame only through c - 1. A
// write on it is an initiator-contract fault. Debug transport carries the boot backdoor (R6).
class lt final : private imem_holder, public lt_view_base {
public:
    lt(sc_core::sc_module_name name, const config_identity& identity, const control_frame& frame,
       fault_sink& faults, const sc_core::sc_time& period, std::uint32_t size_bytes);
    const instruction_core& functional_core() const { return imem_core; }

private:
    access_result bus_access(bool is_read, std::uint32_t offset, unsigned length,
                             std::uint8_t enables, std::uint32_t wdata,
                             std::uint64_t cycle) override;
    void validate_params(std::vector<std::string>& why) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

class ut final : private imem_holder, public ut_view_base {
public:
    ut(sc_core::sc_module_name name, const config_identity& identity, fault_sink& faults,
       std::uint32_t size_bytes);
    const instruction_core& functional_core() const { return imem_core; }

private:
    access_result bus_access(bool is_read, std::uint32_t offset, unsigned length,
                             std::uint8_t enables, std::uint32_t wdata,
                             std::uint64_t cycle) override;
    void validate_params(std::vector<std::string>& why) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
};

} // namespace imem

} // namespace kalam::ip::memory
