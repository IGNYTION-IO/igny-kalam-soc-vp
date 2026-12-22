// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : memory_core.hpp
// Created     : 2026-11-26
// Description : IMEM and DMEM functional cores.
// =============================================================================
// Memory functional cores. Spec v1.2.1 section 3 (memory map), section 6 (MEM-01, MEM-03, MEM-04),
// MAP-01, MAP-05, KSB-01, KSB-02, and Kalam IP contract 3 (C1.4, C1.6, R6). One implementation
// shared by the UT and LT views; it knows no time, CPU, address or neighbour.
#pragma once
#include <kalam/ip/engine.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace kalam::ip::memory {

// MAP-05 size domains.
bool imem_size_allowed(std::uint32_t bytes); // 256, 512 or 1024
bool dmem_size_allowed(std::uint32_t bytes); // a power of two from 256 to 4096

// A word array of flip-flops with byte lanes (MEM-03, MEM-04), shared by both memories. Every word
// is 0 after a reset edge; boot_hold does not clear it. It changes only by a staged write plan at
// its closing edge (KSB-01) or by the boot backdoor (R6), never by a read.
class storage_core : public clocked_core, protected access_map {
public:
    // `size_bytes` is the chip-level IMEM_BYTES or DMEM_BYTES (MAP-05), given by the platform.
    // A size that is not a positive multiple of 4 cannot be modelled and throws; the views refuse
    // any size outside MAP-05 at end of elaboration.
    explicit storage_core(std::uint32_t size_bytes);
    storage_core(const storage_core&) = delete;
    storage_core& operator=(const storage_core&) = delete;

    // clocked_core
    access_map& bus() override { return *this; }
    const access_map& bus() const override { return *this; }
    std::size_t input_count() const override { return 0; }
    void step(const edge_input&, output_sink&) override;
    // Without a plan or a reset, nothing in a memory changes.
    void advance_idle(std::uint64_t, const ctrl_state&, const std::uint32_t*) override {}
    std::optional<std::uint64_t> next_output_edge(std::uint64_t) const override {
        return std::nullopt; // a memory drives no device-visible output
    }
    void power_on(output_sink&) override {} // no outputs

    // Observation for tests. Valid only after the first reset edge.
    std::uint32_t size_bytes() const { return size_; }
    std::size_t words() const { return words_.size(); }
    bool ready() const { return valid_; }
    std::uint32_t word(std::size_t index) const { return words_.at(index); }

protected:
    // access_map: everything but decode, which differs per memory. An entry id is a word index.
    regs::read_result read(regs::reg_id, std::uint32_t offset, unsigned length) const override;
    regs::read_result debug_read(regs::reg_id id, std::uint32_t offset,
                                 unsigned length) const override {
        return read(id, offset, length);
    }
    bool has_read_effect(regs::reg_id) const override { return false; }
    regs::read_receipt make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const override;
    regs::write_plan plan_write(regs::reg_id, std::uint32_t offset, unsigned length,
                                std::uint8_t enables, std::uint32_t wdata, std::uint64_t epoch,
                                std::uint64_t edge) const override;
    bool accepts_debug_write() const override { return true; }
    void debug_write(regs::reg_id, std::uint32_t offset, unsigned length, std::uint8_t enables,
                     std::uint32_t wdata) override;
    std::size_t entry_count() const override { return 0; }
    const char* entry_name(regs::reg_id) const override { return nullptr; }

    // A naturally aligned 1, 2 or 4 byte access inside the array, for debug and data accesses.
    regs::decode_result decode_in_array(std::uint32_t offset, unsigned length,
                                        std::uint8_t enables) const;

private:
    std::uint32_t size_;
    std::vector<std::uint32_t> words_;
    bool valid_ = false; // false until the first reset edge

    void store(regs::reg_id word, std::uint32_t mask, std::uint32_t bits);
};

// B9, data memory: a KSB target. Byte, halfword and word accesses, naturally aligned, at an offset
// below DMEM_BYTES; the decoder has already removed the region bits (MAP-01, contract C1.2).
class data_core final : public storage_core {
public:
    using storage_core::storage_core;
    regs::decode_result decode(regs::op, std::uint32_t offset, unsigned length,
                               std::uint8_t enables) const override;
};

// B2, instruction memory: the fetch port reads the word at pc[IMEM_AW+1:2] (MEM-01), so pc bits
// above IMEM_BYTES alias and pc[1:0] must be 0. It has no KSB path: the decoder never forwards a
// load or store here (MAP-07). A debug access must lie inside IMEM_BYTES, and a debug write is one
// whole aligned word, as the boot port writes (MEM-02).
class instruction_core final : public storage_core {
public:
    using storage_core::storage_core;
    regs::decode_result decode(regs::op, std::uint32_t offset, unsigned length,
                               std::uint8_t enables) const override;
};

} // namespace kalam::ip::memory
