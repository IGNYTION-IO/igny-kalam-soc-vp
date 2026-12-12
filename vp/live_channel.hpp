// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : live_channel.hpp
// Created     : 2026-12-11
// Description : Simulator side of the terminal channel and cycle rate cap.
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <ostream>
#include <stdexcept>
#include <streambuf>
#include <sys/socket.h>
#include <thread>
#include <vector>

namespace kalam::vp {

class live_channel {
public:
    explicit live_channel(int fd) : fd_(fd) {
        int type = 0;
        socklen_t length = sizeof(type);
        if (getsockopt(fd_, SOL_SOCKET, SO_TYPE, &type, &length) || type != SOCK_SEQPACKET)
            throw std::invalid_argument("invalid live socket");
    }

    void console(std::uint8_t byte) { send_packet(std::array<std::uint8_t, 2>{'C', byte}); }

    void gpio(std::uint64_t cycle, std::uint8_t out, std::uint8_t oe) {
        auto packet = stamped<11>('G', cycle);
        packet[9] = out;
        packet[10] = oe;
        send_packet(packet);
    }

    void press(std::uint64_t cycle, unsigned pin) {
        auto packet = stamped<10>('P', cycle);
        packet[9] = static_cast<std::uint8_t>(pin);
        send_packet(packet);
    }

    void status(std::uint64_t cycle) {
        const auto now = clock::now();
        if (now < next_status_) return;
        send_packet(stamped<9>('S', cycle));
        next_status_ = now + std::chrono::milliseconds(50);
    }

    void receive(std::vector<unsigned>& presses) {
        for (unsigned i = 0; i < 128 && !quit_; ++i) {
            std::array<std::uint8_t, 3> packet{};
            const auto size = recv(fd_, packet.data(), packet.size(), MSG_DONTWAIT);
            if (size < 0 && errno == EINTR) continue;
            if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
            if (size == 1 && packet[0] == 'Q') quit_ = true;
            else if (size == 2 && packet[0] == 'B' && packet[1] < 8) presses.push_back(packet[1]);
            else throw std::runtime_error("live socket disconnected or sent an invalid request");
        }
    }

    bool quit() const { return quit_; }

private:
    using clock = std::chrono::steady_clock;

    template<std::size_t Size>
    static std::array<std::uint8_t, Size> stamped(char type, std::uint64_t cycle) {
        std::array<std::uint8_t, Size> packet{};
        packet[0] = static_cast<std::uint8_t>(type);
        for (unsigned i = 0; i < 8; ++i) packet[8 - i] = static_cast<std::uint8_t>(cycle >> (i * 8));
        return packet;
    }

    template<std::size_t Size>
    void send_packet(const std::array<std::uint8_t, Size>& packet) {
        // A paused terminal can delay simulation progress without changing the result.
        ssize_t size;
        do {
            size = send(fd_, packet.data(), packet.size(), MSG_NOSIGNAL);
        } while (size < 0 && errno == EINTR);
        if (size != static_cast<ssize_t>(packet.size()))
            throw std::runtime_error("cannot deliver live socket packet");
    }

    int fd_;
    bool quit_ = false;
    clock::time_point next_status_{};
};

// SIM_PUTC is already settled by the platform before it reaches this stream.
class live_console_buffer final : public std::streambuf {
public:
    live_console_buffer(std::streambuf& file, live_channel& channel) : file_(file), channel_(channel) {}

protected:
    int_type overflow(int_type c) override {
        if (traits_type::eq_int_type(c, traits_type::eof())) return traits_type::not_eof(c);
        if (traits_type::eq_int_type(file_.sputc(traits_type::to_char_type(c)), traits_type::eof()))
            return traits_type::eof();
        channel_.console(static_cast<std::uint8_t>(c));
        return c;
    }
    int sync() override { return file_.pubsync(); }

private:
    std::streambuf& file_;
    live_channel& channel_;
};

class cycle_pacer {
public:
    explicit cycle_pacer(std::uint64_t speed)
        : speed_(speed), interval_(speed ? std::clamp<std::uint64_t>(speed / 1000, 1, 128) : 128) {}

    bool due(std::uint64_t cycle) const { return cycle % interval_ == 0; }

    template<class Service>
    void pace(std::uint64_t cycle, Service service) {
        if (!speed_) return;
        if (!started_) {
            started_ = true;
            origin_ = clock::now();
        }
        const double target = static_cast<double>(cycle) / static_cast<double>(speed_);
        for (;;) {
            const double elapsed = std::chrono::duration<double>(clock::now() - origin_).count();
            if (elapsed >= target || !service()) return;
            std::this_thread::sleep_for(std::chrono::duration<double>(std::min(target - elapsed, 0.001)));
        }
    }

private:
    using clock = std::chrono::steady_clock;
    std::uint64_t speed_, interval_;
    bool started_ = false;
    clock::time_point origin_;
};

} // namespace kalam::vp
