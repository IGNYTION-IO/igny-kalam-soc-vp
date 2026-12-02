// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : decoded_platform.hpp
// Created     : 2026-11-27
// Description : Platform graph: CPU, memories and peripherals behind the KSB decoder.
// =============================================================================
#pragma once
#include <kalam/platform/memory_platform.hpp>
#include <kalam/ip/gpio/gpio_views.hpp>
#include <kalam/ip/ksb_decoder/decoder_views.hpp>
#include <kalam/platform/simulation_control.hpp>
#include <functional>
#include <map>

namespace kalam::platform {
// A failure-only connection for an occupied slot with no implemented model. It
// never supplies device data or a successful completion, and is not an IP view.
class unavailable_connection : public sc_core::sc_module {
public:
    tlm_utils::simple_target_socket<unavailable_connection> socket{"socket"};
    explicit unavailable_connection(sc_core::sc_module_name name) : sc_module(name) {
        socket.register_b_transport(this, &unavailable_connection::access);
        socket.register_transport_dbg(this, &unavailable_connection::debug);
    }
private:
    static void refuse(tlm::tlm_generic_payload& gp) {
        gp.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
        if (auto* status = gp.get_extension<kalam::access_status>()) {
            status->result = kalam::access_status::category::blocked;
            status->code = "IP_NOT_IMPLEMENTED";
            status->question.clear();
        }
    }
    void access(tlm::tlm_generic_payload& gp, sc_core::sc_time&) { refuse(gp); }
    unsigned debug(tlm::tlm_generic_payload& gp) { refuse(gp); return 0; }
};

// Partial graph: real memories, decoder and available peripheral models. Missing
// models remain occupied in the generated map and refuse accesses; they are not holes.
class decoded_platform : public memory_platform {
public:
    console_output console;
    exit_control exit;
    decoded_platform(sc_core::sc_module_name name, cpu::rung kind, std::ostream& output = std::cout)
        : memory_platform(name, kind), console("console", output), exit("exit", domain) {
        domain.attach([this](auto, const auto&) { console.settle(); exit.settle(); });
        std::vector<unsigned> slots;
        for (const auto* bank : regs::generated::peripheral_banks) slots.push_back(bank->slot);
        const ip::ksb_decoder::address_map map(dmem_bytes.get_value(), slots);
        const auto identity = generated_identity();
        if (kind == cpu::rung::ut) {
            decoder_ut_ = std::make_unique<ip::ksb_decoder::ut>("decoder", identity, faults, map);
            bindings.add(*decoder_ut_);
            cpu0.data.bind(decoder_ut_->ksb()); decoder_ut_->dmem().bind(dmem_view().socket);
        } else {
            decoder_lt_ = std::make_unique<ip::ksb_decoder::lt>("decoder", identity, domain, faults, domain.period(), map);
            bindings.add(*decoder_lt_);
            cpu0.data.bind(decoder_lt_->ksb()); decoder_lt_->dmem().bind(dmem_view().socket);
        }
        using builder = std::function<std::unique_ptr<ip::view_base>(const regs::bank_desc&)>;
        const std::map<std::string, builder> builders{
            {"gpio", [this, kind](const regs::bank_desc& bank) {
                return make_peripheral<ip::gpio::ut, ip::gpio::lt>(bank, kind);
            }},
            {"counters", [this, kind](const regs::bank_desc& bank) {
                return make_peripheral<ip::counters::ut, ip::counters::lt>(bank, kind);
            }},
            {"simctl", [this, kind](const regs::bank_desc& bank) {
                auto view = make_peripheral<ip::simctl::ut, ip::simctl::lt>(bank, kind);
                auto& ports = dynamic_cast<ip::simctl::host_ports&>(*view);
                ports.console.bind(console); ports.exit_out.bind(exit);
                // Ask the decoder's map so every alias and generated slot is covered.
                domain.add_commit_barrier([this, index = bank.slot](const cpu::memory_request& request) {
                    const auto route = address_map().select(request.address);
                    return route.to == ip::ksb_decoder::target::peripheral && route.slot == index;
                });
                return view;
            }},
        };
        for (const auto* bank : regs::generated::peripheral_banks) {
            const auto found = builders.find(bank->ip);
            if (found == builders.end()) {
                const auto guard_name = "unavailable_slot_" + std::to_string(bank->slot);
                auto guard = std::make_unique<unavailable_connection>(guard_name.c_str());
                slot(bank->slot).bind(guard->socket);
                unavailable_.push_back(bank);
                guards_.push_back(std::move(guard));
            } else {
                auto view = found->second(*bank);
                if (kind == cpu::rung::ut) bindings.add(dynamic_cast<ip::ut_view_base&>(*view));
                else bindings.add(dynamic_cast<ip::lt_view_base&>(*view));
                slot(bank->slot).bind(view->socket);
                peripherals_.emplace(bank->instance, std::move(view));
            }
        }
    }
    ip::view_base& decoder_view() { return decoder_ut_ ? static_cast<ip::view_base&>(*decoder_ut_) : *decoder_lt_; }
    ip::view_base& peripheral_view(const std::string& name) { return *peripherals_.at(name); }
    const ip::ksb_decoder::address_map& address_map() const { return decoder_ut_ ? decoder_ut_->map() : decoder_lt_->map(); }
    const std::vector<const regs::bank_desc*>& unavailable_peripherals() const { return unavailable_; }
private:
    ip::ksb_decoder::router::initiator_socket& slot(unsigned index) {
        return decoder_ut_ ? decoder_ut_->slot(index) : decoder_lt_->slot(index);
    }
    template<class UT, class LT>
    std::unique_ptr<ip::view_base> make_peripheral(const regs::bank_desc& bank, cpu::rung kind) {
        const std::string full = bank.instance;
        if (full.rfind("soc.", 0) != 0 || full.find('.', 4) != std::string::npos)
            throw std::invalid_argument("peripheral profile requires a direct soc child");
        const auto leaf = full.substr(4);
        if (kind == cpu::rung::ut) return std::make_unique<UT>(leaf.c_str(), bank, generated_identity(), faults);
        return std::make_unique<LT>(leaf.c_str(), bank, generated_identity(), domain, faults, domain.period());
    }
    std::unique_ptr<ip::ksb_decoder::ut> decoder_ut_;
    std::unique_ptr<ip::ksb_decoder::lt> decoder_lt_;
    std::map<std::string, std::unique_ptr<ip::view_base>> peripherals_;
    std::vector<std::unique_ptr<unavailable_connection>> guards_;
    std::vector<const regs::bank_desc*> unavailable_;
};
}
