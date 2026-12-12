// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : gdb_driver.cpp
// Created     : 2026-12-05
// Description : Bind and drive a loopback GDB connection between CPU gates.
// =============================================================================
#include <kalam/debug/gdb_driver.hpp>
#include <riscv/debug/session.hpp>
#include <riscv/debug/tcp.hpp>
#include <cci_configuration>
#include <cerrno>
#include <chrono>
#include <limits>
#include <ostream>
#include <system_error>

namespace kalam::debug {
namespace {
namespace rsp = riscv::debug;
using clock = std::chrono::steady_clock;
constexpr auto reply_timeout = std::chrono::seconds(2);
constexpr unsigned wait_ms = 10;

class connection_driver final : public rsp::stop_sink {
public:
    connection_driver(platform::debug_session& session, rsp::tcp_transport& socket,
                      std::ostream& diagnostics, const gdb_driver::ready_callback& ready)
        : session_(session), target_(session.target()), socket_(socket), diagnostics_(diagnostics),
          ready_(ready) {}

    platform::debug_session_report run() {
        auto report = session_.report();
        while (report.phase == platform::session_phase::staged ||
               report.phase == platform::session_phase::running) {
            session_.advance(*this);
            report = session_.report();
        }
        if (report.phase != platform::session_phase::parked || !report.stop ||
            report.stop->reason != rsp::stop_kind::attach)
            throw gdb_startup_refused(report.detail.empty()
                ? "the simulator did not reach its initialized GDB attach stop" : report.detail);

        const auto endpoint = socket_.local_endpoint();
        ready_(platform::debug_endpoint{endpoint.address, endpoint.port});

        for (;;) {
            if (report.phase == platform::session_phase::finished) {
                drain_reply();
                return report;
            }
            service();
            if (client_ && client_->closing() == rsp::close_reason::killed) {
                if (!parked()) session_.advance(*this);
                throw std::runtime_error("debugger killed the run");
            }
            if (parked())
                socket_.wait(wait_ms);
            else {
                session_.advance(*this);
                report = session_.report();
            }
        }
    }

    void stopped(const rsp::stop_record& stop) override {
        if (client_) client_->stopped(stop);
    }

private:
    bool parked() const {
        return std::holds_alternative<rsp::stop_record>(target_.inspect());
    }

    void lose_client() {
        socket_.close_client();
        if (client_) client_->connection_lost();
    }

    void service_client() {
        try {
            const auto input = socket_.receive();
            if (input.closed) {
                lose_client();
                return;
            }
            if (!input.data.empty()) client_->feed(input.data);
            const auto output = client_->take_output();
            if (!output.empty()) socket_.queue(output);
            if (!socket_.flush()) lose_client();
        } catch (const std::length_error&) {
            lose_client();
        }
    }

    bool reply_pending() const {
        return socket_.connected() && (socket_.output_pending() || client_->output_pending());
    }

    void drain_reply() {
        const auto deadline = clock::now() + reply_timeout;
        while (reply_pending() && clock::now() < deadline) {
            socket_.wait(wait_ms);
            service_client();
        }
        socket_.close_client();
    }

    void service() {
        if (socket_.connected()) {
            service_client();
            if (socket_.connected())
                socket_.accept_client();  // Reject a second connection while a client is active.
        }
        if (client_) {
            switch (client_->closing()) {
            case rsp::close_reason::detached:
                drain_reply();
                client_.reset();
                break;
            case rsp::close_reason::lost:
                if (!client_->cleanup_complete()) {
                    if (parked() && !reported_cleanup_failure_) {
                        diagnostics_ << "GDB client cleanup failed: " << client_->last_refusal() << '\n';
                        reported_cleanup_failure_ = true;
                    }
                    if (socket_.accept_client()) socket_.close_client();
                    return;
                }
                client_.reset();
                break;
            default:
                return;
            }
        }
        if (!parked() || !socket_.accept_client()) return;
        if (attached_) session_.renew_stop_token();
        client_ = std::make_unique<rsp::session>(target_, [](auto) {});
        attached_ = true;
        reported_cleanup_failure_ = false;
    }

    platform::debug_session& session_;
    rsp::target& target_;
    rsp::tcp_transport& socket_;
    std::ostream& diagnostics_;
    const gdb_driver::ready_callback& ready_;
    std::unique_ptr<rsp::session> client_;
    bool attached_ = false;
    bool reported_cleanup_failure_ = false;
};
}

struct gdb_driver::implementation {
    cci::cci_originator originator{"GDB driver"};
    cci::cci_param<bool> enable{"soc.debug0.enabled", false, "Enable loopback GDB",
                                cci::CCI_ABSOLUTE_NAME, originator};
    cci::cci_param<unsigned> port{"soc.debug0.port", 0u, "Loopback GDB port",
                                   cci::CCI_ABSOLUTE_NAME, originator};
    cci::cci_param<bool> wait{"soc.debug0.wait_for_client", true, "Wait for GDB at boot",
                              cci::CCI_ABSOLUTE_NAME, originator};
    std::unique_ptr<rsp::tcp_transport> socket;

    implementation() {
        enable.lock();
        port.lock();
        wait.lock();
        if (!enable.get_value()) return;
        const auto number = port.get_value();
        if (number > std::numeric_limits<std::uint16_t>::max())
            throw gdb_startup_refused("soc.debug0.port must be in 0..65535");
        if (!wait.get_value())
            throw gdb_startup_refused("soc.debug0.wait_for_client must be true when GDB is enabled");
        try {
            socket = std::make_unique<rsp::tcp_transport>(
                rsp::endpoint{"127.0.0.1", static_cast<std::uint16_t>(number)});
        } catch (const std::system_error& error) {
            if (error.code().value() == EADDRINUSE)
                throw gdb_startup_refused("soc.debug0.port " + std::to_string(number) + " is in use");
            throw gdb_startup_refused(error.what());
        }
    }
};

gdb_driver::gdb_driver() try : impl_(std::make_unique<implementation>()) {
} catch (const gdb_startup_refused&) {
    throw;
} catch (const std::exception& error) {
    throw gdb_startup_refused(error.what());
}

gdb_driver::~gdb_driver() = default;

bool gdb_driver::enabled() const noexcept {
    return impl_->socket != nullptr;
}

platform::debug_session_plan gdb_driver::configure(platform::debug_session_plan plan) const {
    if (enabled()) {
        const auto endpoint = impl_->socket->local_endpoint();
        plan.stop_on_attach = true;
        plan.endpoint = platform::debug_endpoint{endpoint.address, endpoint.port};
    }
    return plan;
}

platform::debug_session_report gdb_driver::run(platform::debug_session& session, std::ostream& diagnostics,
                                               const ready_callback& ready) {
    if (!enabled()) throw std::logic_error("GDB driver is disabled");
    if (!ready) throw std::logic_error("GDB driver needs a ready callback");
    return connection_driver(session, *impl_->socket, diagnostics, ready).run();
}
}
