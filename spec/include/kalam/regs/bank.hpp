// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : bank.hpp
// Created     : 2026-11-13
// Description : Register bank: decode, read, write planning and receipts.
// =============================================================================
#pragma once
#include <kalam/regs/types.hpp>
#include <stdexcept>
#include <vector>

namespace kalam::regs {
class bank {
    const bank_desc& desc_;
    bank_hooks& hooks_;
    std::vector<std::uint32_t> values_, valid_;

    const reg_desc& at(reg_id id) const {
        if (id >= desc_.count) throw std::invalid_argument("invalid register id");
        return desc_.registers[id];
    }

public:
    // Descriptor and hook lifetimes exceed this bank. Construction is not a reset.
    bank(const bank_desc& desc, bank_hooks& hooks)
        : desc_(desc), hooks_(hooks), values_(desc.count, 0), valid_(desc.count, 0) {
        if (!desc.registers || desc.count >= invalid_id || desc.window_bytes != 256)
            throw std::invalid_argument("invalid bank descriptor");
        for (std::size_t i = 0; i < desc.count; ++i) {
            const auto& r = desc.registers[i];
            if (r.id != i || (r.stored_mask & r.computed_mask) ||
                ((r.writable_mask | r.w1c_mask) & ~r.stored_mask))
                throw std::invalid_argument("invalid register descriptor");
        }
    }
    decode_result decode(op operation, std::uint32_t offset, unsigned length,
                         std::uint8_t enables) const {
        if (operation != op::read && operation != op::write &&
            operation != op::debug_read && operation != op::debug_write)
            return {status::contract, invalid_id, nullptr};
        if (offset >= desc_.window_bytes || length == 0 || length > 4 ||
            (length != 1 && length != 2 && length != 4) || offset % length || enables > 15)
            return {status::contract, invalid_id, nullptr};
        if (length != 4 || enables != 15)
            return {status::subword, invalid_id, nullptr};
        // Peripheral debug writes are outside the memory-only boot backdoor.
        if (operation == op::debug_write)
            return {status::contract, invalid_id, nullptr};
        for (std::size_t i = 0; i < desc_.count; ++i)
            if (desc_.registers[i].offset == offset) return {status::ok, reg_id(i), nullptr};
        return {status::hole, invalid_id, nullptr}; // MAP-06: read zero / ignore write.
    }
    read_result peek(reg_id id) const {
        if (id >= desc_.count) return {status::contract, 0, false, nullptr};
        const auto& r = at(id);
        if (r.mode == access::wo) return {status::ok, 0, true, nullptr};
        if ((valid_[id] & r.stored_mask) != r.stored_mask)
            return {status::blocked, 0, false, "unready_or_unknown_reset"};
        std::uint32_t value = values_[id] & r.stored_mask;
        if (r.computed_mask) {
            const auto result = hooks_.computed_value(id);
            if (result.st != status::ok || !result.value_valid)
                return {result.st == status::ok ? status::blocked : result.st,
                        0, false, result.question};
            value |= result.value & r.computed_mask;
        }
        return {status::ok, value & r.readable_mask, true, nullptr};
    }
    bool has_read_effect(reg_id id) const { return at(id).on_read != read_effect::none; }
    write_plan plan_write(reg_id id, std::uint32_t wdata, std::uint64_t epoch,
                          std::uint64_t edge) const {
        write_plan plan{status::contract, id, epoch, edge, 0, 0, 0, wdata};
        if (id >= desc_.count) return plan;
        const auto& r = at(id);
        plan.st = status::ok;
        // RO writes cannot create a read receipt, query computed state or invoke a hook.
        if (r.mode == access::ro) return plan;
        plan.store_mask = r.writable_mask;
        plan.store_bits = wdata & r.writable_mask;
        plan.w1c_bits = wdata & r.w1c_mask;
        plan.st = hooks_.admit_write(plan);
        return plan;
    }
    void apply(const write_plan& plan) {
        const auto& r = at(plan.id);
        if (plan.st != status::ok || plan.store_mask != r.writable_mask ||
            plan.store_bits != (plan.wdata & r.writable_mask) ||
            plan.w1c_bits != (plan.wdata & r.w1c_mask))
            throw std::invalid_argument("invalid write plan");
        values_[plan.id] = ((values_[plan.id] & ~plan.store_mask) | plan.store_bits) & ~plan.w1c_bits;
        // W1C zero leaves an unknown bit unknown; writing one defines it as zero.
        valid_[plan.id] |= plan.store_mask | plan.w1c_bits;
    }
    void apply_hw(reg_id id, std::uint32_t value, std::uint32_t mask) {
        const auto& r = at(id);
        if (mask & ~r.stored_mask) throw std::invalid_argument("hardware mask exceeds bank storage");
        values_[id] = (values_[id] & ~mask) | (value & mask);
        valid_[id] |= mask;
    }
    void reset() {
        for (std::size_t i = 0; i < desc_.count; ++i) {
            const auto& r = desc_.registers[i];
            values_[i] = r.reset_type == reset_kind::specified ? r.reset_value & r.stored_mask : 0;
            valid_[i] = r.reset_type == reset_kind::specified ? r.stored_mask : 0;
        }
    }
    std::uint32_t valid_mask(reg_id id) const {
        const auto& r = at(id);
        auto result = valid_[id];
        if (r.computed_mask) {
            const auto computed = hooks_.computed_value(id);
            if (computed.st == status::ok && computed.value_valid) result |= r.computed_mask;
        }
        return result;
    }
    const bank_desc& describe() const { return desc_; }
};
}
