// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : ksb_pins.hpp
// Created     : 2026-11-27
// Description : Word-aligned adapter from RTL KSB pins to TLM-2.0 IP targets.
// =============================================================================
#pragma once
#include <kalam/adapters/sdk.hpp>
#include <kalam/ip/view.hpp>
#include <tlm_utils/simple_initiator_socket.h>
#include <array>
#include <functional>
#include <optional>
#include <stdexcept>

namespace kalam::adapters {
using pure_ksb_reader = std::function<kalam::ip::access_result(std::uint32_t)>;

// Composition supplies the pure read surface separately from real TLM access.
// A peripheral register bank already owns decode, WO reads, holes and validity.
inline pure_ksb_reader register_reader(const kalam::regs::bank& bank) {
    return [&bank](std::uint32_t address) {
        kalam::ip::access_result result;
        const auto decoded = bank.decode(kalam::regs::op::read, address, 4, 15);
        if (decoded.st == kalam::regs::status::hole) result.outcome = kalam::ip::access_outcome::hole;
        else if (decoded.st != kalam::regs::status::ok) {
            result.outcome = kalam::ip::access_outcome::blocked;
            result.code = "peek-decode-refused";
            result.question = decoded.question;
        } else {
            const auto value = bank.peek(decoded.id);
            if (value.st != kalam::regs::status::ok || !value.value_valid) {
                result.outcome = kalam::ip::access_outcome::blocked;
                result.code = "peek-value-refused";
                result.question = value.question;
            } else result.rdata = value.value;
        }
        return result;
    };
}
// Spec v1.2.1 KSB-01..04. The platform binds one target using target-local byte
// addresses; global decoding/one-hot slave selection remains its responsibility.
class ksb_pins : public sc_core::sc_module {
public:
    sc_core::sc_in<bool> clk{"clk"}, rst_n{"rst_n"}, boot_hold{"boot_hold"}, halted{"halted"};
    sc_core::sc_in<sc_dt::sc_uint<32>> ksb_addr{"ksb_addr"}, ksb_wdata{"ksb_wdata"};
    sc_core::sc_in<sc_dt::sc_uint<4>> ksb_be{"ksb_be"};
    sc_core::sc_in<bool> ksb_re{"ksb_re"}, ksb_we{"ksb_we"};
    sc_core::sc_out<sc_dt::sc_uint<32>> ksb_rdata{"ksb_rdata"};
    tlm_utils::simple_initiator_socket<ksb_pins> socket{"socket"};

    struct statistics {
        std::uint64_t peeks = 0, transports = 0, reads = 0, writes = 0;
    } stats;
    bool failed() const { return failed_; }
    const std::string& failure_code() const { return failure_; }
    const char* target_rung() const { return target_.rung(); }

    ksb_pins(sc_core::sc_module_name name, kalam::ip::lt_view_base& target,
             const kalam::ip::control_frame& controls, kalam::ip::fault_sink& faults,
             const sc_core::sc_time& period, pure_ksb_reader reader)
        : ksb_pins(name, target, &target, nullptr, controls, faults, period, std::move(reader)) {}
    ksb_pins(sc_core::sc_module_name name, kalam::ip::ut_view_base& target,
             const kalam::ip::control_frame& controls, kalam::ip::fault_sink& faults,
             const sc_core::sc_time& period, pure_ksb_reader reader)
        : ksb_pins(name, target, nullptr, &target, controls, faults, period, std::move(reader)) {}

private:
    using category = kalam::access_status::category;
    struct request {
        bool read, write;
        std::uint32_t address, data;
        unsigned enables;
        bool active() const { return read || write; }
        bool operator==(const request& b) const {
            return read == b.read && write == b.write && (!active() ||
                (address == b.address && (!write || (data == b.data && enables == b.enables))));
        }
    };
    struct staged { request bus; std::uint32_t value; std::uint64_t cycle; };
    kalam::ip::view_base& target_;
    kalam::ip::lt_view_base* lt_;
    kalam::ip::ut_view_base* ut_;
    const kalam::ip::control_frame& controls_;
    kalam::ip::fault_sink& faults_;
    sc_core::sc_time period_;
    pure_ksb_reader reader_;
    sc_core::sc_event refresh_;
    std::optional<staged> pending_;
    std::uint64_t cycle_ = 0;
    bool failed_ = false;
    std::string failure_;

    ksb_pins(sc_core::sc_module_name name, kalam::ip::view_base& target,
             kalam::ip::lt_view_base* lt, kalam::ip::ut_view_base* ut,
             const kalam::ip::control_frame& controls, kalam::ip::fault_sink& faults,
             const sc_core::sc_time& period, pure_ksb_reader reader)
        : sc_module(name), target_(target), lt_(lt), ut_(ut), controls_(controls), faults_(faults), period_(period), reader_(std::move(reader)) {
        require_admitted_runtime();
        if (period <= sc_core::SC_ZERO_TIME || period.value() % 2)
            throw std::invalid_argument("KSB_PERIOD_REFUSED: positive even-tick period required");
        if (lt && lt->period() != period)
            throw std::invalid_argument("KSB_PERIOD_REFUSED: target and shared clock periods differ");
        if (!reader_) throw std::invalid_argument("KSB_PEEK_REFUSED: a pure target reader is required");
        socket.bind(target.socket);
        SC_METHOD(combinational);
        sensitive << ksb_addr << ksb_re << ksb_we << ksb_be << ksb_wdata << rst_n << boot_hold << halted << refresh_;
        SC_METHOD(prepare);
        sensitive << clk.neg();
        dont_initialize();
        SC_METHOD(close);
        sensitive << clk.pos();
        dont_initialize();
    }

    request sample() const {
        return {ksb_re.read(), ksb_we.read(), ksb_addr.read().to_uint(), ksb_wdata.read().to_uint(), ksb_be.read().to_uint()};
    }
    void fail(const std::string& code, const std::string& detail,
              kalam::ip::fault_kind kind = kalam::ip::fault_kind::model_fault) {
        if (failed_) return;
        failed_ = true;
        failure_ = code;
        faults_.fault({kind, name(), code, detail, cycle_});
    }
    // This is the C7' pure map read, never transport_dbg or b_transport.
    // Timeline settlement is performed separately by close(), before peeking.
    kalam::ip::access_result peek(const request& r) {
        ++stats.peeks;
        kalam::ip::access_result result;
        if (!target_.eng().ready()) {
            result.outcome = kalam::ip::access_outcome::model_fault;
            result.code = "target-unready";
            return result;
        }
        return reader_(r.address);
    }
    void combinational() {
        try { update_read(); }
        catch (const sc_core::sc_unwind_exception&) { throw; }
        catch (const std::exception& e) { fail("ksb-framework", e.what()); ksb_rdata.write(0); }
    }
    void update_read() {
        const auto r = sample();
        if (pending_ && !(r == pending_->bus))
            fail("ksb-request-changed", "request changed after falling-edge admission");
        std::uint32_t value = 0;
        if (!failed_ && r.read && !r.write && rst_n.read() && !boot_hold.read() && !halted.read()) {
            const auto v = peek(r);
            // Transient addresses during delta settling have no committed outcome.
            if (v.outcome == kalam::ip::access_outcome::ok || v.outcome == kalam::ip::access_outcome::hole) value = v.rdata;
        }
        ksb_rdata.write(value);
    }
    bool transport(const staged& s) {
        std::array<unsigned char, 4> data{}, enables{};
        for (unsigned i = 0; i < 4; ++i) {
            data[i] = static_cast<unsigned char>(s.bus.data >> (8 * i));
            enables[i] = (s.bus.enables & (1u << i)) ? TLM_BYTE_ENABLED : TLM_BYTE_DISABLED;
        }
        tlm::tlm_generic_payload payload;
        kalam::access_status status;
        status.result = category::model_fault;
        status.code = "status-unfilled";
        payload.set_extension(&status);
        struct cleanup { tlm::tlm_generic_payload& p; ~cleanup() { p.clear_extension<kalam::access_status>(); } } cleanup{payload};
        payload.set_command(s.bus.read ? tlm::TLM_READ_COMMAND : tlm::TLM_WRITE_COMMAND);
        payload.set_address(s.bus.address);
        payload.set_data_ptr(data.data());
        payload.set_data_length(4);
        payload.set_streaming_width(4);
        if (s.bus.write) { payload.set_byte_enable_ptr(enables.data()); payload.set_byte_enable_length(4); }
        payload.set_response_status(tlm::TLM_INCOMPLETE_RESPONSE);
        auto delay = sc_core::SC_ZERO_TIME;
        const auto before = sc_core::sc_time_stamp();
        ++stats.transports;
        socket->b_transport(payload, delay);
        if (delay != sc_core::SC_ZERO_TIME || sc_core::sc_time_stamp() != before) {
            fail("ksb-target-time", "UT/LT target must answer with zero delay and no wait");
            return false;
        }
        if (payload.get_response_status() != tlm::TLM_OK_RESPONSE ||
            (status.result != category::ok && status.result != category::hole)) {
            fail("ksb-target-response", "target response/status refused: " + status.code + " " + status.question);
            return false;
        }
        std::uint32_t observed = 0;
        for (unsigned i = 0; i < 4; ++i) observed |= std::uint32_t(data[i]) << (8 * i);
        if (s.bus.read && observed != s.value) {
            fail("ksb-peek-mismatch", "normal read differs from the word presented to RTL");
            return false;
        }
        if (s.bus.read) ++stats.reads; else ++stats.writes;
        return true;
    }
    void prepare() {
        if (failed_) return;
        try {
            if (sc_core::sc_time_stamp().value() != cycle_ * period_.value() + period_.value() / 2)
                throw std::logic_error("falling edge is outside the shared phase");
            if (!controls_.published(cycle_)) throw std::logic_error("current control frame is unpublished");
            const auto ctrl = controls_.at(cycle_);
            if (ctrl.rst_n != rst_n.read() || ctrl.boot_hold != boot_hold.read())
                throw std::logic_error("pins differ from the published control frame");
            // UT keeps its own logical-step frame. Admit the first released
            // cycle before its deferred closing-edge transaction.
            if (ut_ && ctrl.rst_n && !ctrl.boot_hold) ut_->set_boot_hold(false);
            const auto r = sample();
            if (!r.active()) return;
            if ((r.read && r.write) || !ctrl.rst_n || ctrl.boot_hold || halted.read()) {
                fail("ksb-protocol", "KSB-04: simultaneous access or access during reset/hold/halt",
                     kalam::ip::fault_kind::initiator_contract);
                return;
            }
            if (r.address & 3u) {
                fail("ksb-word-address", "this endpoint requires a word-aligned KSB address",
                     kalam::ip::fault_kind::initiator_contract);
                return;
            }
            std::uint32_t value = 0;
            if (r.read) {
                const auto v = peek(r);
                if (v.outcome != kalam::ip::access_outcome::ok && v.outcome != kalam::ip::access_outcome::hole) {
                    fail("ksb-peek-refused", std::string(v.code ? v.code : "unknown peek outcome") +
                         (v.question ? " question=" + std::string(v.question) : ""));
                    return;
                }
                value = v.rdata;
            }
            pending_ = staged{r, value, cycle_};
            // LT stages its real access in cycle c; its engine commits at c+1.
            if (lt_) transport(*pending_);
        } catch (const sc_core::sc_unwind_exception&) { throw; }
        catch (const std::exception& e) { fail("ksb-framework", e.what()); }
    }
    void close() {
        if (failed_) return;
        try {
            ++cycle_;
            if (sc_core::sc_time_stamp().value() != cycle_ * period_.value())
                throw std::logic_error("rising edge is outside the shared phase");
            if (pending_) {
                if (!(sample() == pending_->bus)) throw std::logic_error("unstable closing-edge request");
                // UT commits inside b_transport, so defer it to the actual edge.
                if (ut_) transport(*pending_);
                pending_.reset();
            }
            if (failed_) return;
            if (!controls_.published(cycle_ - 1)) throw std::logic_error("closing-edge control is unpublished");
            if (lt_) lt_->settle(sc_core::sc_time_stamp());
            else {
                const auto ctrl = controls_.at(cycle_ - 1);
                if (!ctrl.rst_n) ut_->reset();
                ut_->set_boot_hold(ctrl.boot_hold);
            }
            refresh_.notify(sc_core::SC_ZERO_TIME);
        } catch (const sc_core::sc_unwind_exception&) { throw; }
        catch (const std::exception& e) { fail("ksb-framework", e.what()); }
    }
};
}
