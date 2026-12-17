// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spis_views.hpp
// Created     : 2026-12-01
// Description : SPI slave timing views (UT, LT) and the boot port.
// =============================================================================
// SPI slave timing views (UT, LT). The slave is one device on an external SPI host's
// transaction-level bus (kalam/ip/spim/spi_bus.hpp): each chip-select change and each byte arrives
// as one call, the byte with the host's clock timing. A view turns the call into the host's pin
// drive on the clock (the core's inputs) and answers the host with what the slave drives on MISO
// when the host samples it, from a copy of the core's SPI logic. Words the host writes to the
// instruction memory leave through the boot port. The views own timing, ports, parameters and
// deviations only; the function is in spis_core.
#pragma once
#include <kalam/ip/spim/spi_bus.hpp>
#include <kalam/ip/spis/spis_core.hpp>
#include <kalam/ip/view.hpp>

#include <iosfwd>
#include <set>
#include <string>
#include <vector>

namespace kalam::ip::spis {

// The boot port (MEM-02, BOOT-03, BOOT-04): the slave's path into the instruction memory. The
// platform binds it to the memory's boot backdoor, which accepts a write only while boot_hold is
// applied (R6) and wraps a word index beyond the memory within it (BOOT-03). Each call moves one
// whole word; false means the memory refused it, and the memory reports why.
class boot_port_if : public virtual sc_core::sc_interface {
public:
    // Write `word` at word `index` at sc_time_stamp() + delay.
    virtual bool write_word(std::uint8_t index, std::uint32_t word,
                            const sc_core::sc_time& delay) = 0;
    // The word at `index` as the memory holds it now.
    virtual bool read_word(std::uint8_t index, std::uint32_t& word) const = 0;
};

// The SPI slave's own parameters, shared by both views.
struct params {
    cci::cci_param<unsigned> mailbox_words;
    cci::cci_param<bool> host_write_wins;
    cci::cci_param<unsigned> synchronizer_stages;
    params();
    // Appends one refusal per unsupported value; returns true when all are supported.
    bool validate(std::vector<std::string>& why) const;
};

struct core_holder {
    core spis_core;
    explicit core_holder(const regs::bank_desc& d) : spis_core(d) {}
};

// The boot port side of both views: the core's IMEM reader, and the delivery of its word writes.
class boot_side : public imem_reader {
public:
    sc_core::sc_port<boot_port_if, 1, sc_core::SC_ZERO_OR_MORE_BOUND> boot{"boot"};

    // imem_reader
    std::uint32_t imem_word(std::uint8_t index, std::uint64_t edge) const override;
    std::uint32_t peek_word(std::uint8_t index) const override;

    std::uint64_t boot_writes() const { return writes_; }
    std::uint64_t boot_refusals() const { return refusals_; }

protected:
    boot_side() = default;
    // One of the core's output records: a word's index, then the word on the same edge.
    void deliver_boot(const output_record&, const sc_core::sc_time& delay);
    // A model fault on the slave's edge `edge`.
    virtual void boot_fault(const char* code, const std::string& detail,
                            std::uint64_t edge) const = 0;

private:
    std::uint32_t index_ = 0;
    bool have_index_ = false;
    std::uint64_t writes_ = 0;
    mutable std::uint64_t refusals_ = 0;
};

// The bus side of both views: what the host's calls become, and the faults its commands raise.
class bus_device : public spim::spi_device_if, public host_monitor {
public:
    sc_core::sc_export<spim::spi_device_if> spi{"spi"};

    // spi_device_if
    void chip_select(bool selected, const sc_core::sc_time& delay) override;
    std::uint8_t transfer(const spim::spi_frame&, const sc_core::sc_time& delay) override;

    // host_monitor
    void mailbox_index_undefined(std::uint8_t command, std::uint8_t index,
                                 std::uint64_t edge) override;
    void transaction_overlong(std::uint8_t command, std::uint64_t edge) override;

    std::uint64_t transfers() const { return transfers_; }
    std::uint64_t refused_transfers() const { return refused_; }

protected:
    explicit bus_device(const core& c) : core_(c) {}
    // The host's drive now: deselected, SCLK and MOSI low, until its first call (datasheet).
    pins drive_{false, false, true};
    // Place a chip-select change on the clock.
    virtual void select(bool selected, const sc_core::sc_time& delay) = 0;
    // The byte's first edge, with every earlier edge applied and SCLK at the frame's CPOL level;
    // false when the byte cannot be placed on the clock (the view has reported why).
    virtual bool begin(const spim::spi_frame&, const sc_core::sc_time& delay,
                       std::uint64_t& first) = 0;
    // Make the host's drive the core's input, from the byte's first edge to its end.
    virtual void drive_lines(const schedule&) = 0;
    // The answer the host gets, made from the slave's state at `from`: the MISO level in each of
    // the cycles `samples`.
    virtual void answered(const core::prediction&, std::uint64_t from,
                          const std::vector<std::uint64_t>& samples) = 0;
    virtual std::uint64_t applied() const = 0;
    // The reset and boot_hold published so far, if edges after the call's can have their own.
    virtual const control_frame* controls() const = 0;
    // The host broke the slave's bus contract on edge `edge`.
    virtual void host_fault(const char* code, const std::string& detail, std::uint64_t edge) = 0;

private:
    const core& core_;
    std::uint64_t transfers_ = 0, refused_ = 0;
};

// LT: each pin change lands on the clock edge the host's frame names. Exact to the clock, except
// where the host's SCLK idle level must be placed after the slave has run past the select (the
// datasheet). A byte is answered whole when it starts; each bit of the answer is then compared
// with what the slave drove when the host sampled it, and a difference is a model fault.
class lt final : private core_holder, public lt_view_base, public boot_side, public bus_device {
public:
    params spis_params;

    lt(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_core::sc_time& period);

    const core& functional_core() const { return spis_core; }

private:
    struct answered_bit {
        std::uint64_t cycle; // the host samples MISO here
        bool level;          // the level it was answered
    };
    using answer = std::vector<answered_bit>; // one byte's, in cycle order
    const control_frame& frame_;
    std::vector<answer> answers_; // bytes answered, with samples the slave has not reached
    std::uint64_t mismatches_ = 0;
    bool selected_ = false;     // the host's select, as last placed
    bool level_known_ = false;  // SCLK has been set to the host's CPOL in this selection
    sc_core::sc_time select_at_;
    std::set<std::uint64_t> catch_up_; // edges the view wakes at, after each byte
    sc_core::sc_event catch_up_event_;

    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
    void after_access() override;
    void after_settle() override;
    void boot_fault(const char* code, const std::string& detail,
                    std::uint64_t edge) const override;
    void select(bool selected, const sc_core::sc_time& delay) override;
    bool begin(const spim::spi_frame&, const sc_core::sc_time& delay,
               std::uint64_t& first) override;
    void drive_lines(const schedule&) override;
    void answered(const core::prediction&, std::uint64_t from,
                  const std::vector<std::uint64_t>& samples) override;
    std::uint64_t applied() const override { return eng().applied(); }
    const control_frame* controls() const override { return &frame_; }
    void host_fault(const char* code, const std::string& detail, std::uint64_t edge) override;
    void check_answers();
    void on_catch_up();
    void arm_catch_up();
};

// UT: no time passes. A selection takes effect at the host's first byte or its deselect, and each
// byte runs within the host's call over its clocks, as UT steps of this view, so the registers
// and the instruction memory hold its result when the call returns.
class ut final : private core_holder, public ut_view_base, public boot_side, public bus_device {
public:
    params spis_params;

    ut(sc_core::sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults);

    const core& functional_core() const { return spis_core; }

private:
    bool pending_select_ = false; // selected, not yet placed on the clock

    void validate_params(std::vector<std::string>& why) const override;
    void write_ip_stats(std::ostream&) const override;
    void deliver_to_devices(const output_record&, const sc_core::sc_time& delay) override;
    void boot_fault(const char* code, const std::string& detail,
                    std::uint64_t edge) const override;
    void select(bool selected, const sc_core::sc_time& delay) override;
    bool begin(const spim::spi_frame&, const sc_core::sc_time& delay,
               std::uint64_t& first) override;
    void drive_lines(const schedule&) override;
    // The byte runs to its end within the call: nothing can change the answer.
    void answered(const core::prediction&, std::uint64_t,
                  const std::vector<std::uint64_t>&) override {}
    std::uint64_t applied() const override { return eng().applied(); }
    const control_frame* controls() const override { return nullptr; }
    void host_fault(const char* code, const std::string& detail, std::uint64_t edge) override;
    void place_select(bool sclk);
};

} // namespace kalam::ip::spis
