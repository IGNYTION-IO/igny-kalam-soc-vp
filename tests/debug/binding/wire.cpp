// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : wire.cpp
// Created     : 2026-12-01
// Description : Exercise the real CPU binding through a loopback debugger session.
// =============================================================================
#include <kalam/debug/binding.hpp>
#include <kalam/platform/decoded_platform.hpp>
#include <riscv/debug/session.hpp>
#include <riscv/debug/tcp.hpp>
#include <cci/utils/broker.h>
#include <chrono>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace rsp = riscv::debug;

namespace {
void prove_loss_recovery(kalam::debug::binding& target, bool running) {
    rsp::session first(target, [](auto) {});
    if (running) {
        first.feed("$c#63");
        if (target.advance()) throw std::runtime_error("continue stopped before the running-loss probe");
    }
    first.connection_lost();
    if (running) {
        if (first.cleanup_complete()) throw std::runtime_error("running loss cleaned up before the stop");
        const auto stop = target.advance();
        if (!stop || stop->reason != rsp::stop_kind::interrupt)
            throw std::runtime_error("running loss did not latch an interrupt");
        first.stopped(*stop);
    }
    if (!first.cleanup_complete()) throw std::runtime_error("lost client did not clean up");

    rsp::session replacement(target, [](auto) {});
    replacement.feed("$c#63");
    for (int gate = 0; gate < 18; ++gate) {
        const auto stop = target.advance();
        if (!stop) continue;
        if (stop->reason == rsp::stop_kind::exit && stop->exit_value == 0) return;
        throw std::runtime_error("replacement client stopped before firmware EXIT");
    }
    throw std::runtime_error("replacement client did not reach firmware EXIT");
}
}

int sc_main(int argc, char** argv) try {
    if (argc < 2 || argc > 3) return 2;
    const std::string mode = argv[1];
    if (mode != "ut" && mode != "lt") return 2;
    const std::string loss = argc == 3 ? argv[2] : "";
    if (!loss.empty() && loss != "parked" && loss != "running") return 2;
    cci::cci_register_broker(new cci_utils::broker("Debug binding wire proof"));
    std::ostringstream console;
    kalam::platform::decoded_platform soc(
        "soc", mode == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt, console);
    soc.loader.stage({{0,0x100000b7},{4,0x04100113},{8,0x002080a3},
                      {12,0x0010c183},{16,0x20001237},{20,0xf0322023},{24,0xf0022223}});
    soc.cpu0.run_cycles(18);
    kalam::debug::binding target(soc, true);
    while (!target.advance()) {}
    if (!loss.empty()) {
        prove_loss_recovery(target, loss == "running");
        const auto& cpu = soc.cpu0.result();
        if (cpu.fetches != 7 || cpu.writes != 3 || console.str() != "A")
            throw std::runtime_error("lost-client recovery changed the firmware outcome");
        std::cout << "BINDING_LOSS_RECOVERY_PASS " << mode << ' ' << loss << '\n';
        return 0;
    }
    rsp::tcp_transport socket;
    std::cout << "GDB_ENDPOINT " << socket.local_endpoint().address << ':' << socket.port() << std::endl;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!socket.accept_client()) {
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("attach timed out");
        socket.wait(10);
    }
    rsp::close_reason reason = rsp::close_reason::active;
    rsp::session connection(target, [&](auto event) { reason = event; });
    while (std::chrono::steady_clock::now() < deadline) {
        socket.accept_client();
        const auto input = socket.receive();
        if (input.closed) {
            connection.connection_lost();
            throw std::runtime_error("test client disconnected before EXIT");
        }
        if (!input.data.empty()) connection.feed(input.data);
        if (reason == rsp::close_reason::killed) throw std::runtime_error("debugger killed the run");
        const auto stop = target.advance();
        if (stop) connection.stopped(*stop);
        const auto output = connection.take_output();
        if (!output.empty()) socket.queue(output);
        if (!socket.flush()) throw std::runtime_error("failed to send debugger response");
        if (stop && stop->terminal && !socket.output_pending()) {
            const auto& cpu = soc.cpu0.result();
            if (stop->reason != rsp::stop_kind::exit || stop->exit_value != 0 || cpu.fetches != 7 ||
                cpu.writes != 3 || console.str() != "A") throw std::runtime_error("unexpected terminal state");
            std::cout << "BINDING_WIRE_TARGET_PASS " << mode << '\n';
            return 0;
        }
        if (stop) socket.wait(2);
    }
    throw std::runtime_error("debugger test deadline exceeded");
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
