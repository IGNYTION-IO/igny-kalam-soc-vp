// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : decoder_core.hpp
// Created     : 2026-11-26
// Description : KSB address decoder functional core: selection and unmapped answers.
// =============================================================================
// B10, the KSB address decoder: Spec v1.2.1 section 3 (memory map), MAP-01, MAP-02, MAP-07, KSB-05,
// and Kalam IP contract 3 (C1.2, C1.5', C1.8). Plain C++: no time, no SystemC, no TLM.
#pragma once
#include <kalam/ip/engine.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace kalam::ip::ksb_decoder {

// Where one KSB address goes. KSB-05: exactly one slave, or none for an unmapped address.
enum class target : std::uint8_t { dmem, peripheral, unmapped };

struct route {
    target to;
    unsigned slot;        // the peripheral slot addr[11:8]; 0 for any other target
    std::uint32_t offset; // the offset inside the slave's window (C1.2); the address if unmapped
    const char* rule;     // the requirement that decided it: "MAP-01", "MAP-02" or "MAP-07"
};

// MAP-01 region selection: addr[31:28], and addr[11:8] in region 0x2. Address bits outside a
// region's window are ignored, so each region aliases within its own window. Which slots hold an
// instance is a structural fact of the chip configuration, supplied by the platform (C5.1); any
// other slot selects nothing (MAP-02). DMEM_BYTES is the chip parameter soc.dmem_bytes; MAP-05
// fixes the map whatever the size, and the DMEM instance refuses a size outside MAP-05.
class address_map {
public:
    static constexpr unsigned slot_count = 16;

    // Throws std::invalid_argument when the DMEM size is not a power of two of at least 4 bytes
    // (its alias cannot be modelled), or when a slot is outside 0..15 or given twice.
    address_map(std::uint32_t dmem_bytes, const std::vector<unsigned>& occupied_slots);

    route select(std::uint32_t address) const;

    std::uint32_t dmem_bytes() const { return dmem_bytes_; }
    bool occupied(unsigned slot) const { return slot < slot_count && occupied_[slot]; }
    const std::vector<unsigned>& slots() const { return slots_; } // ascending

private:
    std::uint32_t dmem_bytes_;
    std::array<bool, slot_count> occupied_{};
    std::vector<unsigned> slots_;
};

// The decoder's own answer to an address that selects no slave (MAP-02) and to the
// instruction-memory region (MAP-07): a load returns 0 and a store has no effect; neither halts.
// It has no flop, so a reset changes nothing and it drives no output. Its accesses still pass K2
// admission in the engine, as every IP's do (C1.5'). The router hands it the full address.
class unmapped_core final : public clocked_core, private access_map {
public:
    unmapped_core() = default;
    unmapped_core(const unmapped_core&) = delete;
    unmapped_core& operator=(const unmapped_core&) = delete;

    // clocked_core
    access_map& bus() override { return *this; }
    const access_map& bus() const override { return *this; }
    std::size_t input_count() const override { return 0; }
    void step(const edge_input&, output_sink&) override;
    void advance_idle(std::uint64_t, const ctrl_state&, const std::uint32_t*) override {}
    std::optional<std::uint64_t> next_output_edge(std::uint64_t) const override {
        return std::nullopt;
    }
    void power_on(output_sink&) override {}

private:
    // access_map. Normal reads and writes of 1, 2 or 4 bytes, naturally aligned, with enables
    // inside the access, are accepted; a debug read transfers nothing (there is nothing to read)
    // and a debug write is refused, as for any target that is not a memory (C1.6).
    regs::decode_result decode(regs::op, std::uint32_t address, unsigned length,
                               std::uint8_t enables) const override;
    regs::read_result read(regs::reg_id, std::uint32_t, unsigned) const override;
    regs::read_result debug_read(regs::reg_id, std::uint32_t, unsigned) const override;
    bool has_read_effect(regs::reg_id) const override { return false; }
    regs::read_receipt make_receipt(regs::reg_id, std::uint64_t, std::uint64_t) const override;
    regs::write_plan plan_write(regs::reg_id, std::uint32_t, unsigned, std::uint8_t,
                                std::uint32_t wdata, std::uint64_t epoch,
                                std::uint64_t edge) const override;
    bool accepts_debug_write() const override { return false; }
    void debug_write(regs::reg_id, std::uint32_t, unsigned, std::uint8_t,
                     std::uint32_t) override;
    std::size_t entry_count() const override { return 0; }
    const char* entry_name(regs::reg_id) const override { return nullptr; }
};

} // namespace kalam::ip::ksb_decoder
