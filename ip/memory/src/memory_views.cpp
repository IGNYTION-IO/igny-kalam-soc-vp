// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : memory_views.cpp
// Created     : 2026-11-26
// Description : Memory untimed and loosely timed views.
// =============================================================================
// Memory timing views. Timing and the size check only: no access meaning or storage here.
#include <kalam/ip/memory/memory_views.hpp>

namespace kalam::ip::memory {

using namespace sc_core;

namespace {

void check_size(std::uint32_t bytes, bool allowed, const char* param, const char* domain,
                std::vector<std::string>& why) {
    if (allowed) return;
    why.push_back(std::string(param) + " = " + std::to_string(bytes) +
                  " refused (class spec, allowed " + domain + ", MAP-05)");
}

void imem_size(std::uint32_t bytes, std::vector<std::string>& why) {
    check_size(bytes, imem_size_allowed(bytes), "soc.imem_bytes", "256 | 512 | 1024", why);
}

void dmem_size(std::uint32_t bytes, std::vector<std::string>& why) {
    check_size(bytes, dmem_size_allowed(bytes), "soc.dmem_bytes",
               "256 | 512 | 1024 | 2048 | 4096", why);
}

std::string no_output(const output_record& r) {
    return "a memory drives no output, yet port " + std::to_string(r.port) + " changed";
}

// The fetch port: reads only (MEM-01); MEM-02 lets nothing but the boot port write IMEM. The
// caller's enables go to the core, which accepts only a whole enabled word.
access_result fetch(engine& e, bool is_read, std::uint32_t offset, unsigned length,
                    std::uint8_t enables, std::uint64_t cycle) {
    if (is_read) return e.port_read(offset, length, enables, cycle);
    e.report_fault(fault_kind::initiator_contract, "fetch-port-write",
                   "the instruction fetch port is read-only (MEM-01, MEM-02)", cycle);
    access_result r;
    r.outcome = access_outcome::initiator_contract;
    r.code = "fetch-port-write";
    return r;
}

} // namespace

// ---- DMEM -----------------------------------------------------------------------------------

dmem::lt::lt(sc_module_name name, const config_identity& identity, const control_frame& frame,
             fault_sink& faults, const sc_time& period, std::uint32_t size_bytes)
    : dmem_holder(size_bytes),
      lt_view_base(name, "dmem", identity, dmem_core, frame, faults, period) {}

void dmem::lt::validate_params(std::vector<std::string>& why) const {
    dmem_size(dmem_core.size_bytes(), why);
}

void dmem::lt::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record", no_output(r));
}

dmem::ut::ut(sc_module_name name, const config_identity& identity, fault_sink& faults,
             std::uint32_t size_bytes)
    : dmem_holder(size_bytes), ut_view_base(name, "dmem", identity, dmem_core, faults) {}

void dmem::ut::validate_params(std::vector<std::string>& why) const {
    dmem_size(dmem_core.size_bytes(), why);
}

void dmem::ut::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record", no_output(r));
}

// ---- IMEM -----------------------------------------------------------------------------------

imem::lt::lt(sc_module_name name, const config_identity& identity, const control_frame& frame,
             fault_sink& faults, const sc_time& period, std::uint32_t size_bytes)
    : imem_holder(size_bytes),
      lt_view_base(name, "imem", identity, imem_core, frame, faults, period) {}

access_result imem::lt::bus_access(bool is_read, std::uint32_t offset, unsigned length,
                                   std::uint8_t enables, std::uint32_t, std::uint64_t cycle) {
    return fetch(engine_, is_read, offset, length, enables, cycle);
}

void imem::lt::validate_params(std::vector<std::string>& why) const {
    imem_size(imem_core.size_bytes(), why);
}

void imem::lt::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record", no_output(r));
}

imem::ut::ut(sc_module_name name, const config_identity& identity, fault_sink& faults,
             std::uint32_t size_bytes)
    : imem_holder(size_bytes), ut_view_base(name, "imem", identity, imem_core, faults) {}

access_result imem::ut::bus_access(bool is_read, std::uint32_t offset, unsigned length,
                                   std::uint8_t enables, std::uint32_t, std::uint64_t cycle) {
    return fetch(engine_, is_read, offset, length, enables, cycle);
}

void imem::ut::validate_params(std::vector<std::string>& why) const {
    imem_size(imem_core.size_bytes(), why);
}

void imem::ut::deliver_to_devices(const output_record& r, const sc_time&) {
    model_fault("unexpected-record", no_output(r));
}

} // namespace kalam::ip::memory
