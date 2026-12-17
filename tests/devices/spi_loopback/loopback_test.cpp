// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : loopback_test.cpp
// Created     : 2026-11-27
// Description : SPI loopback device test behind the SPI master views.
// =============================================================================
// SPI loopback test device on the SPI master's chip select 0, at UT and at LT: every byte sent
// while it is selected comes back unchanged, in every mode and bit order (SPIM-01); a byte sent
// with no select low reaches no device and receives 0. Expected values are typed by hand from
// Spec v1.2.1 section 8 (SPI master table, SPIM-01, SPIM-04).
#include "../../ip/common/bus.hpp"
#include "../../ip/common/check.hpp"
#include "../../ip/common/manifest_identity.hpp"

#include <kalam/devices/spi_loopback.hpp>
#include <kalam/ip/spim/spim_views.hpp>
#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <vector>

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace M = kalam::ip::spim;
namespace D = kalam::regs::generated;

namespace {

const sc_time T(10, SC_NS);
constexpr ctrl_state RUN{true, false, false}, RST{false, false, false};
constexpr std::uint32_t CTRL = 0x00, CLKDIV = 0x04, TXDATA = 0x08, RXDATA = 0x0C, STATUS = 0x10;
constexpr std::uint32_t EN = 1u << 0, LSB = 1u << 3, CS_ASSERT = 1u << 4;
constexpr std::uint32_t BUSY = 1u << 0;
const std::uint32_t bytes[] = {0x00, 0x01, 0x5A, 0x80, 0xC3, 0xFF, 0x12, 0x7E};

struct result {
    std::vector<std::uint32_t> rx;
    std::uint32_t unselected_rx = 99;
};

// Every mode and bit order with the loopback selected, then one byte with no select low.
void script(initiator& cpu, result& out, bool lt) {
    auto tick = [&] { if (lt) wait(T); };
    if (lt) {
        cpu.write(CLKDIV, 0);
        tick();
    }
    unsigned i = 0;
    for (std::uint32_t mode = 0; mode < 4; ++mode)
        for (std::uint32_t lsb = 0; lsb < 2; ++lsb) {
            cpu.write(CTRL, EN | (mode << 1) | (lsb ? LSB : 0) | CS_ASSERT);
            tick();
            cpu.write(TXDATA, bytes[i++]);
            tick();
            while (cpu.read(STATUS) & BUSY) tick();
            tick();
            out.rx.push_back(cpu.read(RXDATA));
            tick();
        }
    cpu.write(CTRL, EN);
    tick();
    cpu.write(TXDATA, 0xA5);
    tick();
    while (cpu.read(STATUS) & BUSY) tick();
    tick();
    out.unselected_rx = cpu.read(RXDATA);
}

struct bench final : sc_module {
    scripted_control frame{RST, no_cycle - 1};
    sticky_fault_sink faults;
    kalam::devices::spi_loopback lt_wire{"lt_wire"}, ut_wire{"ut_wire"};
    // A second wire on cs1, never selected: a transfer that reaches it went to the wrong select.
    kalam::devices::spi_loopback lt_other{"lt_other"}, ut_other{"ut_other"};
    std::unique_ptr<M::lt> lt_spim;
    std::unique_ptr<M::ut> ut_spim;
    initiator lt_cpu{"lt_cpu"}, ut_cpu{"ut_cpu"};
    result lt_out, ut_out;
    explicit bench(sc_module_name n) : sc_module(n) {
        frame.set_from(1, RUN);
        lt_spim = std::make_unique<M::lt>("lt_spim", D::soc_spim0, manifest_identity(), frame,
                                          faults, T);
        ut_spim = std::make_unique<M::ut>("ut_spim", D::soc_spim0, manifest_identity(), faults);
        lt_spim->cs0(lt_wire.spi);
        ut_spim->cs0(ut_wire.spi);
        lt_spim->cs1(lt_other.spi);
        ut_spim->cs1(ut_other.spi);
        lt_cpu.socket.bind(lt_spim->socket);
        ut_cpu.socket.bind(ut_spim->socket);
        SC_THREAD(lt_run);
        SC_THREAD(ut_run);
    }
    void lt_run() {
        wait_until(T);
        script(lt_cpu, lt_out, true);
    }
    void ut_run() {
        ut_spim->reset();
        script(ut_cpu, ut_out, false);
    }
};

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam device test broker"));
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    // An error is shown and counted, not thrown: this script expects none, and a throw inside an
    // access would unwind past the initiator's attached status extension.
    sc_report_handler::set_actions(SC_ERROR, SC_DISPLAY);
    bench b("b");
    sc_start(T * 2000.0);

    add_case("SPIM-01, SPIM-04: the loopback returns every byte, in every mode and bit order, at "
             "UT and LT; with no select low nothing answers and RXDATA receives 0", [&] {
        for (const result* r : {&b.lt_out, &b.ut_out}) {
            CHECK_EQ(r->rx.size(), 8u);
            for (std::size_t i = 0; i < r->rx.size(); ++i) CHECK_EQ(r->rx[i], bytes[i]);
            CHECK_EQ(r->unselected_rx, 0u);
        }
        for (const auto* w : {&b.lt_wire, &b.ut_wire}) {
            CHECK_EQ(w->bytes(), 8u);
            CHECK_EQ(w->selections(), 1u); // CS_ASSERT stays 1 across the eight CTRL stores
            CHECK(!w->selected());
        }
        for (const auto* w : {&b.lt_other, &b.ut_other}) {
            CHECK_EQ(w->bytes(), 0u);
            CHECK_EQ(w->selections(), 0u);
        }
        CHECK(b.faults.empty());
        CHECK_EQ(sc_report_handler::get_count(SC_ERROR), 0);
    });
    return run_all(argc > 1 ? argv[1] : "");
}
