// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : decoder_core.cpp
// Created     : 2026-11-26
// Description : KSB address decoder functional core: selection and unmapped answers.
// =============================================================================
// The KSB address decoder's functional core. See decoder_core.hpp for the requirements.
#include <kalam/ip/ksb_decoder/decoder_core.hpp>

#include <algorithm>
#include <stdexcept>
#include <string>

namespace kalam::ip::ksb_decoder {

namespace {
constexpr regs::decode_result contract{regs::status::contract, regs::invalid_id, nullptr};
} // namespace

address_map::address_map(std::uint32_t dmem_bytes, const std::vector<unsigned>& occupied_slots)
    : dmem_bytes_(dmem_bytes) {
    if (dmem_bytes < 4 || (dmem_bytes & (dmem_bytes - 1)) != 0)
        throw std::invalid_argument("DMEM size must be a power of two of at least 4 bytes, not " +
                                    std::to_string(dmem_bytes));
    for (const unsigned s : occupied_slots) {
        if (s >= slot_count)
            throw std::invalid_argument("peripheral slot " + std::to_string(s) +
                                        " is outside addr[11:8] (0 to 15)");
        if (occupied_.at(s))
            throw std::invalid_argument("peripheral slot " + std::to_string(s) + " given twice");
        occupied_.at(s) = true;
    }
    slots_ = occupied_slots;
    std::sort(slots_.begin(), slots_.end());
}

route address_map::select(std::uint32_t address) const {
    switch (address >> 28) { // MAP-01: the region is addr[31:28]
    case 0x0: // the instruction-memory region is reachable only by fetch and SPI boot (MAP-07)
        return {target::unmapped, 0, address, "MAP-07"};
    case 0x1: // DMEM aliases within DMEM_BYTES (MAP-01, MAP-05)
        return {target::dmem, 0, address & (dmem_bytes_ - 1), "MAP-01"};
    case 0x2: { // a peripheral slot is addr[11:8]; addr[27:12] are ignored; the window is 256 B
        const unsigned slot = (address >> 8) & 0xF;
        if (occupied_[slot]) return {target::peripheral, slot, address & 0xFF, "MAP-01"};
        return {target::unmapped, 0, address, "MAP-02"};
    }
    default:
        return {target::unmapped, 0, address, "MAP-02"};
    }
}

regs::decode_result unmapped_core::decode(regs::op operation, std::uint32_t address,
                                          unsigned length, std::uint8_t enables) const {
    switch (operation) {
    case regs::op::read:
    case regs::op::write:
        if (length != 1 && length != 2 && length != 4) return contract;
        if (address % length != 0) return contract;
        if (enables >> length) return contract; // an enable outside the access
        return {regs::status::ok, 0, nullptr};
    case regs::op::debug_read: // nothing to read: zero bytes transferred (C1.6)
        return {regs::status::hole, regs::invalid_id, nullptr};
    default:
        return contract;
    }
}

regs::read_result unmapped_core::read(regs::reg_id, std::uint32_t, unsigned) const {
    return {regs::status::ok, 0, true, nullptr}; // MAP-02: a load returns 0x0000_0000
}

regs::read_result unmapped_core::debug_read(regs::reg_id, std::uint32_t, unsigned) const {
    return {regs::status::hole, 0, false, nullptr};
}

regs::read_receipt unmapped_core::make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const {
    throw std::logic_error("an unmapped read has no side effect, so no receipt");
}

regs::write_plan unmapped_core::plan_write(regs::reg_id id, std::uint32_t, unsigned, std::uint8_t,
                                           std::uint32_t wdata, std::uint64_t epoch,
                                           std::uint64_t edge) const {
    // MAP-02: a store has no effect. The plan changes no bit; the engine still admits and counts
    // the store at its closing edge.
    return {regs::status::ok, id, epoch, edge, 0, 0, 0, wdata};
}

void unmapped_core::debug_write(regs::reg_id, std::uint32_t, unsigned, std::uint8_t,
                                std::uint32_t) {
    throw std::logic_error("the decoder accepts no debug write of its own");
}

void unmapped_core::step(const edge_input& in, output_sink&) {
    if (!in.ctrl.rst_n) return; // no flop to reset
    if (in.receipt) throw std::logic_error("an unmapped read has no side effect, so no receipt");
    if (in.plan && (in.plan->store_mask || in.plan->store_bits || in.plan->w1c_bits))
        throw std::logic_error("an unmapped store must change nothing");
}

} // namespace kalam::ip::ksb_decoder
