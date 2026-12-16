// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : memory_platform.hpp
// Created     : 2026-11-26
// Description : Platform graph with Harvard IMEM and DMEM and backdoor boot.
// =============================================================================
#pragma once
#include <kalam/platform/backdoor_loader.hpp>
#include <kalam/platform/configuration.hpp>
#include <kalam/platform/ip_bindings.hpp>
#include <kalam/ip/memory/memory_views.hpp>
#include <memory>

namespace kalam::platform {
// Partial composition: real CPU and Harvard memories. The caller must bind cpu0.data
// through an implemented data path to dmem_view().socket before simulation.
class memory_platform : public skeleton {
public:
    cci::cci_param<unsigned> imem_bytes{"imem_bytes", regs::generated::imem_bytes};
    cci::cci_param<unsigned> dmem_bytes{"dmem_bytes", regs::generated::dmem_bytes};
    ip::sticky_fault_sink faults;
    ip_bindings bindings;
    backdoor_loader loader;
    memory_platform(sc_core::sc_module_name name, cpu::rung kind)
        : skeleton(name, kind), bindings(domain, faults),
          loader(domain, kind, imem_bytes.get_value(),
                 [this](auto& gp) { return cpu0.fetch->transport_dbg(gp); },
                 [this] { bindings.check(); }) {
        if (std::string(this->name()) != "soc") throw std::invalid_argument("generated profile requires root soc");
        validate_profile();
        ip::describe_param(imem_bytes, {"structural", "Spec v1.2.1 MAP-05", "ut,lt", "mirrored",
                                      "instruction memory size", "generated profile value"});
        ip::describe_param(dmem_bytes, {"structural", "Spec v1.2.1 MAP-05", "ut,lt", "mirrored",
                                      "data memory size", "generated profile value"});
        const auto identity = generated_identity();
        if (kind == cpu::rung::ut) {
            imem_ut_ = std::make_unique<ip::memory::imem::ut>("imem", identity, faults, imem_bytes.get_value());
            dmem_ut_ = std::make_unique<ip::memory::dmem::ut>("dmem", identity, faults, dmem_bytes.get_value());
            bindings.add(*imem_ut_); bindings.add(*dmem_ut_);
        } else {
            imem_lt_ = std::make_unique<ip::memory::imem::lt>("imem", identity, domain, faults, domain.period(), imem_bytes.get_value());
            dmem_lt_ = std::make_unique<ip::memory::dmem::lt>("dmem", identity, domain, faults, domain.period(), dmem_bytes.get_value());
            bindings.add(*imem_lt_); bindings.add(*dmem_lt_);
        }
        cpu0.fetch.bind(imem_view().socket);
        domain.schedule(sc_core::SC_ZERO_TIME, true, true);
        domain.schedule(domain.period() * 3.0, true, false);
    }
    ip::view_base& imem_view() { return imem_ut_ ? static_cast<ip::view_base&>(*imem_ut_) : *imem_lt_; }
    ip::view_base& dmem_view() { return dmem_ut_ ? static_cast<ip::view_base&>(*dmem_ut_) : *dmem_lt_; }
    const ip::memory::storage_core& imem_core() const {
        return imem_ut_ ? static_cast<const ip::memory::storage_core&>(imem_ut_->functional_core()) : imem_lt_->functional_core();
    }
    const ip::memory::storage_core& dmem_core() const {
        return dmem_ut_ ? static_cast<const ip::memory::storage_core&>(dmem_ut_->functional_core()) : dmem_lt_->functional_core();
    }
protected:
    void end_of_elaboration() override {
        validate_profile();
        skeleton::end_of_elaboration();
        imem_bytes.lock(); dmem_bytes.lock();
    }
private:
    void validate_profile() const {
        if (imem_bytes.get_value() != regs::generated::imem_bytes)
            throw std::invalid_argument("soc.imem_bytes differs from generated profile; regenerate the profile");
        if (dmem_bytes.get_value() != regs::generated::dmem_bytes)
            throw std::invalid_argument("soc.dmem_bytes differs from generated profile; regenerate the profile");
        if (clock_hz.get_value() != regs::generated::clock_hz)
            throw std::invalid_argument("soc.clock_hz differs from generated profile");
        if (quantum_cycles.get_value() != domain.quantum_cycles())
            throw std::invalid_argument("soc.quantum_cycles changed after construction; install presets before constructing the platform");
    }
    std::unique_ptr<ip::memory::imem::ut> imem_ut_;
    std::unique_ptr<ip::memory::dmem::ut> dmem_ut_;
    std::unique_ptr<ip::memory::imem::lt> imem_lt_;
    std::unique_ptr<ip::memory::dmem::lt> dmem_lt_;
};
}
