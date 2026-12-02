// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : simulation_control.hpp
// Created     : 2026-11-27
// Description : Simulation control in the platform: console output, EXIT and stop.
// =============================================================================
#pragma once
#include <kalam/platform/skeleton.hpp>
#include <kalam/ip/simctl/simctl_views.hpp>
#include <iostream>
#include <map>

namespace kalam::platform {
// Host callbacks use annotated time. Drain at real kernel time, including a
// final settlement, so an event cannot print or stop early during CPU run-ahead.
template<class Value>
class host_events : public sc_core::sc_module {
public:
    struct record { Value value; sc_core::sc_time at; };
    SC_HAS_PROCESS(host_events);
    explicit host_events(sc_core::sc_module_name name) : sc_module(name) {
        SC_METHOD(settle); sensitive << wake_; dont_initialize();
    }
    const std::vector<record>& events() const { return events_; }
    void settle() {
        const auto now = sc_core::sc_time_stamp();
        while (!pending_.empty() && pending_.begin()->first <= now) {
            const auto event = *pending_.begin(); pending_.erase(pending_.begin());
            commit(event.second); events_.push_back({event.second, event.first});
        }
        wake_.cancel();
        if (!pending_.empty()) wake_.notify(pending_.begin()->first - now);
    }
protected:
    void enqueue(Value value, const sc_core::sc_time& delay) {
        pending_.emplace(sc_core::sc_time_stamp() + delay, value); settle();
    }
    virtual void commit(Value value) = 0;
private:
    sc_core::sc_event wake_;
    std::multimap<sc_core::sc_time, Value> pending_;
    std::vector<record> events_;
};
class console_output : public host_events<std::uint8_t>, public ip::simctl::console_if {
public:
    console_output(sc_core::sc_module_name name, std::ostream& stream)
        : host_events(name), stream_(stream) {}
    void put_char(std::uint8_t character, const sc_core::sc_time& delay) override { enqueue(character, delay); }
private:
    std::ostream& stream_;
    void commit(std::uint8_t character) override { stream_.put(static_cast<char>(character)); stream_.flush(); }
};
class exit_control : public host_events<std::uint32_t>, public ip::simctl::exit_if {
public:
    exit_control(sc_core::sc_module_name name, execution_domain& domain)
        : host_events(name), domain_(domain) {}
    void exit_request(std::uint32_t code, const sc_core::sc_time& delay) override { enqueue(code, delay); }
private:
    execution_domain& domain_;
    void commit(std::uint32_t code) override {
        if (!domain_.stop_requested()) domain_.request_stop(code);
    }
};
}
