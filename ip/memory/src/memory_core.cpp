// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : memory_core.cpp
// Created     : 2026-11-26
// Description : IMEM and DMEM functional cores.
// =============================================================================
// Memory functional cores. See memory_core.hpp for the requirements each rule implements.
#include <kalam/ip/memory/memory_core.hpp>

#include <stdexcept>

namespace kalam::ip::memory {

namespace {
constexpr regs::decode_result contract{regs::status::contract, regs::invalid_id, nullptr};

// Byte lanes `lane .. lane + length - 1` of a word, restricted to the enabled bytes.
std::uint32_t lane_mask(unsigned lane, unsigned length, std::uint8_t enables) {
    std::uint32_t mask = 0;
    for (unsigned i = 0; i < length; ++i)
        if (enables & (1u << i)) mask |= 0xFFu << (8 * (lane + i));
    return mask;
}
} // namespace

bool imem_size_allowed(std::uint32_t bytes) {
    return bytes == 256 || bytes == 512 || bytes == 1024;
}

bool dmem_size_allowed(std::uint32_t bytes) {
    return bytes >= 256 && bytes <= 4096 && (bytes & (bytes - 1)) == 0;
}

storage_core::storage_core(std::uint32_t size_bytes) : size_(size_bytes) {
    if (size_bytes == 0 || size_bytes % 4 != 0 || size_bytes / 4 >= regs::invalid_id)
        throw std::invalid_argument("memory size must be a positive multiple of 4 bytes");
    words_.assign(size_bytes / 4, 0);
}

regs::decode_result storage_core::decode_in_array(std::uint32_t offset, unsigned length,
                                                  std::uint8_t enables) const {
    if (length != 1 && length != 2 && length != 4) return contract;
    if (offset % length != 0 || offset >= size_) return contract;
    if (enables >> length) return contract; // an enable outside the access
    return {regs::status::ok, regs::reg_id(offset / 4), nullptr};
}

regs::read_result storage_core::read(regs::reg_id id, std::uint32_t offset,
                                     unsigned length) const {
    if (!valid_) return {regs::status::blocked, 0, false, "unready_or_unknown_reset"};
    if (id >= words_.size() || length == 0 || length > 4)
        return {regs::status::contract, 0, false, nullptr};
    const unsigned lane = offset % 4;
    std::uint32_t value = words_[id] >> (8 * lane); // KSB-02: from address and flops only
    if (length < 4) value &= (1u << (8 * length)) - 1;
    return {regs::status::ok, value, true, nullptr};
}

regs::read_receipt storage_core::make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const {
    throw std::logic_error("a memory read has no side effect, so no receipt");
}

regs::write_plan storage_core::plan_write(regs::reg_id id, std::uint32_t offset, unsigned length,
                                          std::uint8_t enables, std::uint32_t wdata,
                                          std::uint64_t epoch, std::uint64_t edge) const {
    // KSB-01, MEM-03: only the enabled bytes of the word, at the closing edge.
    const unsigned lane = offset % 4;
    const std::uint32_t mask = lane_mask(lane, length, enables);
    return {regs::status::ok, id, epoch, edge, mask, (wdata << (8 * lane)) & mask, 0, wdata};
}

void storage_core::debug_write(regs::reg_id id, std::uint32_t offset, unsigned length,
                               std::uint8_t enables, std::uint32_t wdata) {
    const unsigned lane = offset % 4;
    const std::uint32_t mask = lane_mask(lane, length, enables);
    store(id, mask, (wdata << (8 * lane)) & mask);
}

void storage_core::store(regs::reg_id id, std::uint32_t mask, std::uint32_t bits) {
    if (!valid_ || id >= words_.size() || (bits & ~mask))
        throw std::logic_error("invalid memory store");
    words_[id] = (words_[id] & ~mask) | bits;
}

void storage_core::step(const edge_input& in, output_sink&) {
    if (!in.ctrl.rst_n) {
        // MEM-04: every word is 0 when rst_n = 0; a plan due at this edge is never applied.
        words_.assign(words_.size(), 0);
        valid_ = true;
        return;
    }
    if (in.receipt) throw std::logic_error("a memory read has no side effect, so no receipt");
    if (!valid_ || !in.plan) return;
    const auto& p = *in.plan;
    if (p.st != regs::status::ok || p.w1c_bits != 0)
        throw std::logic_error("invalid memory write plan");
    store(p.id, p.store_mask, p.store_bits); // KSB-01: the store takes effect at this edge
}

regs::decode_result data_core::decode(regs::op operation, std::uint32_t offset, unsigned length,
                                      std::uint8_t enables) const {
    if (operation != regs::op::read && operation != regs::op::write &&
        operation != regs::op::debug_read && operation != regs::op::debug_write)
        return contract;
    return decode_in_array(offset, length, enables);
}

regs::decode_result instruction_core::decode(regs::op operation, std::uint32_t offset,
                                             unsigned length, std::uint8_t enables) const {
    switch (operation) {
    case regs::op::read: // the fetch port: one aligned word at pc[IMEM_AW+1:2] (MEM-01)
        if (length != 4 || offset % 4 != 0 || enables != 0xF) return contract;
        return {regs::status::ok, regs::reg_id((offset / 4) % words()), nullptr};
    case regs::op::debug_read:
        return decode_in_array(offset, length, enables);
    case regs::op::debug_write: // the boot port writes whole words only (MEM-02)
        if (length != 4 || enables != 0xF) return contract;
        return decode_in_array(offset, length, enables);
    default: // no KSB write reaches instruction memory (MAP-07, MEM-02)
        return contract;
    }
}

} // namespace kalam::ip::memory
