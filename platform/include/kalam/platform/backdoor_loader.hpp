// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : backdoor_loader.hpp
// Created     : 2026-11-26
// Description : Backdoor loading of a firmware image into the memories.
// =============================================================================
#pragma once
#include <kalam/platform/skeleton.hpp>

namespace kalam::platform {
struct image_word { std::uint32_t byte_address, value; };
// The loader and callback owners must outlive execution; staging owns its copy of the image.
class backdoor_loader {
public:
    using transport = std::function<unsigned(tlm::tlm_generic_payload&)>;
    static constexpr std::uint64_t load_cycle = 3;
    backdoor_loader(execution_domain& domain, cpu::rung kind, unsigned size,
                    transport writer, std::function<void()> check_faults)
        : domain_(domain), kind_(kind), size_(size), writer_(std::move(writer)), check_(std::move(check_faults)) {
        if (size < 4 || size % 4 || !writer_ || !check_) throw std::invalid_argument("invalid backdoor loading contract");
        domain_.add_cycle_barrier(load_cycle);
        domain_.observe_publication([this](auto cycle, const auto&) { if (cycle == load_cycle) load(cycle); });
    }
    backdoor_loader(const backdoor_loader&) = delete;
    backdoor_loader& operator=(const backdoor_loader&) = delete;
    void stage(std::vector<image_word> words) {
        if (domain_.frozen() || staged_) throw std::logic_error("image staging is single-use and precedes elaboration");
        std::sort(words.begin(), words.end(), [](const auto& a, const auto& b) { return a.byte_address < b.byte_address; });
        for (std::size_t i = 0; i < words.size(); ++i) {
            const auto address = words[i].byte_address;
            if (address % 4 || address > size_ - 4 || (i && words[i - 1].byte_address == address))
                throw std::invalid_argument("IMEM staging requires unique aligned in-range words");
        }
        words_ = std::move(words);
        staged_ = true;
    }
    bool staged() const { return staged_; }
    // Historical completion of this transaction, not a promise that a later reset kept its bytes.
    bool completed() const { return completed_; }
    std::size_t completed_words() const { return completed_words_; }
    sc_core::sc_time load_time() const { return load_time_; }
private:
    execution_domain& domain_;
    cpu::rung kind_;
    unsigned size_;
    transport writer_;
    std::function<void()> check_;
    std::vector<image_word> words_;
    bool staged_ = false, completed_ = false;
    std::size_t completed_words_ = 0;
    sc_core::sc_time load_time_;
    void load(std::uint64_t cycle) {
        if (!staged_) throw std::logic_error("backdoor boot requires a staged image");
        if (completed_) throw std::logic_error("backdoor image cannot be loaded twice");
        const auto previous = domain_.at(cycle - 1), current = domain_.at(cycle);
        if (!previous.rst_n || !current.rst_n || !previous.boot_hold || !current.boot_hold || current.retire)
            throw std::logic_error("backdoor load requires two published reset-free held frames");
        const auto now = sc_core::sc_time_stamp();
        if (kind_ == cpu::rung::lt) {
            const auto begin = domain_.period() * double(cycle);
            if (now < begin || now >= begin + domain_.period())
                throw std::logic_error("backdoor load requires a real kernel wait into the load cycle");
        }
        check_();
        load_time_ = now;
        for (const auto& word : words_) {
            unsigned char bytes[4], enables[4]{TLM_BYTE_ENABLED, TLM_BYTE_ENABLED, TLM_BYTE_ENABLED, TLM_BYTE_ENABLED};
            for (unsigned i = 0; i < 4; ++i) bytes[i] = word.value >> (8 * i);
            struct transaction {
                kalam::access_status status;
                tlm::tlm_generic_payload gp;
                transaction() { gp.set_extension(&status); }
                ~transaction() { gp.clear_extension<kalam::access_status>(); }
            } tx;
            auto& gp = tx.gp;
            gp.set_command(tlm::TLM_WRITE_COMMAND); gp.set_address(word.byte_address);
            gp.set_data_ptr(bytes); gp.set_data_length(4); gp.set_streaming_width(4);
            gp.set_byte_enable_ptr(enables); gp.set_byte_enable_length(4);
            gp.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE); gp.set_dmi_allowed(false);
            const auto transferred = writer_(gp);
            check_();
            // Debug completion is the byte count. The view leaves standard status
            // incomplete; an explicitly reported standard or typed error still refuses boot.
            if (transferred != 4 || tx.status.result != kalam::access_status::category::ok ||
                (gp.get_response_status() != tlm::TLM_OK_RESPONSE && gp.get_response_status() != tlm::TLM_INCOMPLETE_RESPONSE) ||
                sc_core::sc_time_stamp() != now)
                throw std::runtime_error("backdoor short/failed/timed debug write at " + std::to_string(word.byte_address) +
                                         " " + tx.status.code + " " + tx.status.question);
            ++completed_words_;
        }
        completed_ = true;
    }
};
}
