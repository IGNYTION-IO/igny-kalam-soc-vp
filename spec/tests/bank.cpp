// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : bank.cpp
// Created     : 2026-11-13
// Description : Tests for the register bank.
// =============================================================================
#include <kalam/regs/bank.hpp>
#include <kalam/regs/generated/banks.hpp>
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <cstring>
using namespace kalam::regs;

struct hooks final : bank_hooks {
    mutable unsigned reads = 0, admissions = 0, receipts = 0;
    read_result value{status::ok, 0, true, nullptr};
    status admission = status::ok;
    read_result computed_value(reg_id) const override { ++reads; return value; }
    read_receipt make_receipt(reg_id id, std::uint64_t epoch, std::uint64_t edge) const override {
        ++receipts; return {id, epoch, edge, std::uint64_t(value.value)};
    }
    status admit_write(const write_plan&) const override { ++admissions; return admission; }
};

int main() {
    static_assert(spim::CLKDIV_DIVISOR_MASK == 0xff);
    static_assert(i2cm::PRESC_PRESCALER_MASK == 0xfff);
    static_assert(spis::CFG_CPHA_SHIFT == 0 && spis::CFG_CPOL_SHIFT == 1);
    hooks h;
    bank gpio_bank(generated::soc_gpio0, h);
    const auto zero = gpio_bank.peek(gpio::OUT_SET);
    assert(zero.st == status::ok && zero.value_valid && zero.value == 0);
    assert(!gpio_bank.peek(gpio::OUT).value_valid);
    assert(gpio_bank.valid_mask(gpio::OUT) == 0);
    gpio_bank.reset();
    assert(gpio_bank.peek(gpio::OUT).value == 0);
    assert(gpio_bank.valid_mask(gpio::OUT) == 255);
    for (auto direction : {op::read, op::write, op::debug_read}) {
        assert(gpio_bank.decode(direction, 0, 4, 15).st == status::ok);
        assert(gpio_bank.decode(direction, 252, 4, 15).st == status::hole);
        assert(gpio_bank.decode(direction, 0, 1, 1).st == status::subword);
        assert(gpio_bank.decode(direction, 0, 4, 3).st == status::subword);
        assert(gpio_bank.decode(direction, 2, 4, 15).st == status::contract);
        assert(gpio_bank.decode(direction, 256, 4, 15).st == status::contract);
    }
    assert(gpio_bank.decode(op::debug_write, 0, 4, 15).st == status::contract);
    assert(gpio_bank.decode(static_cast<op>(255), 0, 4, 15).st == status::contract);
    assert(gpio_bank.decode(op::read, 0, 3, 15).st == status::contract);
    const auto before_hooks = h.admissions;
    auto ro = gpio_bank.plan_write(gpio::IN, UINT32_MAX, 3, 9);
    assert(ro.st == status::ok && ro.store_mask == 0 && h.admissions == before_hooks);
    gpio_bank.apply(ro);
    assert(h.reads == 0 && h.receipts == 0); // No hidden RO read or read effect.
    auto plan = gpio_bank.plan_write(gpio::OUT, UINT32_MAX, 3, 10);
    assert(plan.epoch == 3 && plan.edge == 10);
    assert(gpio_bank.peek(gpio::OUT).value == 0); // Planning is pure.
    gpio_bank.apply(plan);
    assert(gpio_bank.peek(gpio::OUT).value == 255);
    h.admission = status::blocked;
    plan = gpio_bank.plan_write(gpio::OUT, 0, 3, 11);
    assert(plan.st == status::blocked && gpio_bank.peek(gpio::OUT).value == 255);
    try { gpio_bank.apply(plan); assert(false); } catch (const std::invalid_argument&) {}
    assert(gpio_bank.peek(gpio::OUT).value == 255);
    h.admission = status::ok;
    assert(gpio_bank.plan_write(invalid_id, 0, 0, 0).st == status::contract);
    assert(gpio_bank.peek(invalid_id).st == status::contract);
    try { gpio_bank.apply_hw(invalid_id, 0, 0); assert(false); } catch (const std::invalid_argument&) {}
    try { gpio_bank.apply_hw(gpio::IN, 0, 1); assert(false); } catch (const std::invalid_argument&) {}

    h.value = {status::ok, 0xffffffab, true, nullptr};
    assert(gpio_bank.peek(gpio::IN).value == 0xab); // Computed bits also mask reserved bits.
    assert(gpio_bank.peek(gpio::IN).value == 0xab && h.receipts == 0); // Repeated peek is pure.
    bank spi_bank(generated::soc_spim0, h);
    spi_bank.reset();
    assert(spi_bank.peek(spim::CLKDIV).value == 3);
    spi_bank.apply_hw(spim::RXDATA, 0x42, 255);
    spi_bank.apply_hw(spim::STATUS, 2, 2);
    h.value = {status::ok, 1, true, nullptr};
    assert(spi_bank.peek(spim::STATUS).value == 3); // Computed BUSY | stored RX_VALID.
    assert(spi_bank.peek(spim::RXDATA).value == 0x42);
    assert(spi_bank.has_read_effect(spim::RXDATA));
    assert(spi_bank.peek(spim::STATUS).value == 3); // Bank does not eagerly clear RX_VALID.
    auto ignore = spi_bank.plan_write(spim::RXDATA, UINT32_MAX, 1, 2);
    spi_bank.apply(ignore);
    assert(spi_bank.peek(spim::RXDATA).value == 0x42);

    bank slave(generated::soc_spis0, h);
    slave.reset();
    slave.apply_hw(spis::STATUS, 1, 1);
    h.value = {status::ok, 2, true, nullptr};
    assert(slave.peek(spis::STATUS).value == 3);
    slave.apply(slave.plan_write(spis::STATUS, 0, 1, 1));
    assert(slave.peek(spis::STATUS).value == 3);
    slave.apply(slave.plan_write(spis::STATUS, UINT32_MAX, 1, 2));
    assert(slave.peek(spis::STATUS).value == 2); // W1C clears only HOST_WROTE.
    slave.apply_hw(spis::STATUS, 1, 1); // Core's resolved external-event update, after W1C.
    assert(slave.peek(spis::STATUS).value == 3);
    assert(slave.describe().registers[spis::MBOX15].array_index == 15);

    bank counters_bank(generated::soc_cnt0, h);
    assert(counters_bank.has_read_effect(counters::CYCLE_LO));
    assert(!counters_bank.has_read_effect(counters::CYCLE_HI));
    const auto& high = counters_bank.describe().registers[counters::CYCLE_HI];
    assert(std::strcmp(high.conditional_question, "Q-CNT05") == 0);
    h.value = {status::blocked, 99, false, "Q-CNT05"};
    auto blocked = counters_bank.peek(counters::CYCLE_HI);
    assert(blocked.st == status::blocked && !blocked.value_valid);
    assert(std::strcmp(blocked.question, "Q-CNT05") == 0);
    // A core's valid LO snapshot makes only its corresponding HI valid again.
    h.value = {status::ok, 7, true, nullptr};
    const auto receipt = h.make_receipt(counters::CYCLE_LO, 9, 30);
    h.value.value = 8;
    assert(receipt.snapshot == 7 && receipt.epoch == 9 && receipt.edge == 30);
    assert(counters_bank.peek(counters::CYCLE_HI).value_valid);
    // This bank transports receipt data; epoch/edge/one-consumption belong to the real core.

    auto unknown_reg = generated::gpio_registers[0];
    unknown_reg.reset_type = reset_kind::unspecified;
    auto unknown_desc = generated::soc_gpio0;
    unknown_desc.registers = &unknown_reg;
    unknown_desc.count = 1;
    bank unknown(unknown_desc, h);
    unknown.reset();
    assert(unknown.valid_mask(0) == 0 && !unknown.peek(0).value_valid);
    unknown.apply_hw(0, 1, 1);
    assert(unknown.valid_mask(0) == 1 && !unknown.peek(0).value_valid);
    unknown.apply(unknown.plan_write(0, 0, 0, 0));
    assert(unknown.peek(0).value_valid && unknown.peek(0).value == 0);
    std::cout << "BANK_SEMANTICS_OK\n";
}
