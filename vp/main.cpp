// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-12-02
// Description : Simulator entry point: run a staged IMEM image on the UT or LT platform to EXIT.
// =============================================================================
// kalam-vp-sim --rung ut|lt --budget N --image FILE --console FILE --result FILE [--quantum 1]
//              [--set NAME JSON]...
//
// vp/kalam_vp.py checks the ELF and writes FILE as one "<address> <value>" pair of hex words per
// line. This program stages those words through the platform's backdoor, runs to EXIT, budget
// exhaustion or a model failure, writes the PUTC bytes to the console file and the outcome to
// the result file as key=value lines:
//   completion=exited|budget|failed|halted, exit_value=, cycles=, instret=, detail=,
//   halt_cause= and halt_pc= (decimal) for a CPU halt, with the halt's own cycles= and instret=,
//   rung.<component>=<level> for every component that declares an abstraction parameter,
//   view.<block>=<view> for every core block that declares a view parameter
//   (soc.cpu0.core.<block>.view).
// --set presets one CCI parameter, its value written as JSON.
// Exit status: 0 when a result was written, 2 for bad arguments, 3 when the platform refused
// the configuration or the image before any instruction ran, 4 when the run itself went wrong.
#include <kalam/platform/debug_session.hpp>
#if defined(KALAM_HAS_RTL_ALU_ADDER) || defined(KALAM_HAS_RTL_BR_CMP)
#include <kalam/verilator/core_blocks.hpp>
#endif
#include <cci/utils/broker.h>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace P = kalam::platform;

struct usage_error : std::runtime_error { using std::runtime_error::runtime_error; };
struct refusal : std::runtime_error { using std::runtime_error::runtime_error; };

struct no_stops final : riscv::debug::stop_sink {
    void stopped(const riscv::debug::stop_record&) override {}
};

std::uint64_t number(const std::string& text, const char* what) {
    std::size_t used = 0;
    unsigned long long value = 0;
    try {
        value = std::stoull(text, &used, 10);
    } catch (const std::exception&) {
        used = 0;
    }
    if (used != text.size() || text.empty() || text[0] == '-') throw usage_error(std::string("invalid ") + what);
    return value;
}

std::vector<P::image_word> read_image(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw usage_error("cannot read the image file");
    std::vector<P::image_word> words;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string address, value, extra;
        if (!(fields >> address >> value) || (fields >> extra) || address.size() != 8 || value.size() != 8 ||
            address.find_first_not_of("0123456789abcdef") != std::string::npos ||
            value.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw usage_error("malformed image line: " + line);
        words.push_back({std::uint32_t(std::stoul(address, nullptr, 16)), std::uint32_t(std::stoul(value, nullptr, 16))});
    }
    return words;
}

std::string one_line(std::string text) {
    for (auto& c : text)
        if (c == '\n' || c == '\r') c = ' ';
    return text;
}

// Every parameter named <prefix><what><suffix>, keyed by <what>, with its value as text.
std::map<std::string, std::string> parameters(cci::cci_broker_handle broker, const std::string& prefix,
                                              const std::string& suffix) {
    std::map<std::string, std::string> found;
    for (auto& handle : broker.get_param_handles()) {
        const std::string name = handle.name();
        if (name.size() <= prefix.size() + suffix.size() || name.rfind(prefix, 0) != 0 ||
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
        const auto value = handle.get_cci_value();
        found[name.substr(prefix.size(), name.size() - prefix.size() - suffix.size())] =
            value.is_string() ? value.get_string() : value.to_json();
    }
    return found;
}
} // namespace

int sc_main(int argc, char** argv) {
    std::map<std::string, std::string> options;
    std::vector<std::pair<std::string, cci::cci_value>> presets;
    try {
        for (int i = 1; i < argc;) {
            const std::string key = argv[i];
            if (key == "--set") {
                if (i + 2 >= argc) throw usage_error("--set takes a parameter name and a JSON value");
                try {
                    presets.emplace_back(argv[i + 1], cci::cci_value::from_json(argv[i + 2]));
                } catch (const std::exception&) {
                    throw usage_error(std::string("--set ") + argv[i + 1] + ": not a JSON value: " + argv[i + 2]);
                }
                i += 3;
                continue;
            }
            static const char* known[] = {"--rung", "--budget", "--image", "--console", "--result", "--quantum"};
            if (std::find(std::begin(known), std::end(known), key) == std::end(known) || i + 1 >= argc ||
                options.count(key))
                throw usage_error("unknown, repeated or incomplete option " + key);
            options[key] = argv[i + 1];
            i += 2;
        }
        for (const char* required : {"--rung", "--budget", "--image", "--console", "--result"})
            if (!options.count(required)) throw usage_error(std::string("missing ") + required);
        if (options["--rung"] != "ut" && options["--rung"] != "lt") throw usage_error("--rung must be ut or lt");
        if (options.count("--quantum") && number(options["--quantum"], "--quantum") != 1)
            throw usage_error("--quantum must be 1");
    } catch (const usage_error& error) {
        std::cerr << "kalam-vp-sim: " << error.what() << '\n';
        return 2;
    }

    const auto rung = options["--rung"] == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt;
    std::ofstream console(options["--console"], std::ios::binary | std::ios::trunc);
    try {
        const auto budget = number(options["--budget"], "--budget");
        auto words = read_image(options["--image"]);
        if (!console) throw usage_error("cannot write the console file");
        cci::cci_register_broker(new cci_utils::broker("kalam-vp-sim"));
        auto broker = cci::cci_get_global_broker(cci::cci_originator("kalam-vp-sim"));
        if (options.count("--quantum")) broker.set_preset_cci_value("soc.quantum_cycles", cci::cci_value(1u));
        broker.set_preset_cci_value("soc.cpu0.abstraction", cci::cci_value(options["--rung"]));
        for (const auto& [name, value] : presets) broker.set_preset_cci_value(name, value);

        // Everything up to the first advance is the platform admitting the configuration and the
        // image; it reports what it does not admit as an exception.
        // The RTL backends of the core blocks this build compiled; they outlive the session.
        std::unique_ptr<kalam::cpu::alu_adder_rtl> adder;
        std::unique_ptr<kalam::cpu::br_cmp_rtl> comparator;
#ifdef KALAM_HAS_RTL_ALU_ADDER
        adder = kalam::rtl::make_alu_adder();
#endif
#ifdef KALAM_HAS_RTL_BR_CMP
        comparator = kalam::rtl::make_br_cmp();
#endif
        std::unique_ptr<P::debug_session> session;
        std::map<std::string, std::string> rungs, views;
        try {
            session = P::debug_session::make({rung, budget, false, {}}, console);
            for (const auto& [component, level] : parameters(broker, "soc.", ".abstraction"))
                rungs["soc." + component] = level;
            views = parameters(broker, "soc.cpu0.core.", ".view");
            session->stage_imem(std::move(words));
            session->bind_blocks(adder.get(), comparator.get());
        } catch (const std::exception& error) {
            throw refusal(error.what());
        }
        no_stops sink;
        P::debug_session_report report;
        // A plain run settles in a bounded number of advances; a parked session is a driver error.
        for (std::uint64_t step = 0;; ++step) {
            session->advance(sink);
            report = session->report();
            // The checks that run when elaboration ends refuse from the first advance: the session
            // finishes as failed before the CPU exists, with the reason in the detail.
            if (step == 0 && report.phase == P::session_phase::finished &&
                report.completion == P::session_completion::failed && !report.stop && !report.cpu)
                throw refusal(report.detail.empty() ? "the platform refused the configuration" : report.detail);
            if (report.phase != P::session_phase::running) break;
            if (step > budget) throw std::runtime_error("the session kept running past the cycle budget");
        }
        if (report.phase != P::session_phase::finished)
            throw std::runtime_error("the session parked during a plain run");
        console.flush();

        std::ofstream result(options["--result"], std::ios::trunc);
        switch (report.completion) {
        case P::session_completion::exited:
            result << "completion=exited\nexit_value=" << report.stop->exit_value.value() << '\n';
            break;
        case P::session_completion::budget:
            result << "completion=budget\n";
            break;
        case P::session_completion::halted:
            if (!report.halt || !report.stop)
                throw std::logic_error("a halted run carries no halt report");
            result << "completion=halted\nhalt_cause=" << report.stop->target_code
                   << "\nhalt_pc=" << report.halt->pc << '\n';
            break;
        default:
            result << "completion=failed\n";
            break;
        }
        // A halt reports the cycle and instret captured with the halting instruction's pc.
        if (report.halt) result << "cycles=" << report.halt->cycle << "\ninstret=" << report.halt->instret << '\n';
        else if (report.cpu) result << "cycles=" << report.cpu->cycles << "\ninstret=" << report.cpu->retired << '\n';
        if (!report.detail.empty()) result << "detail=" << one_line(report.detail) << '\n';
        for (const auto& [component, level] : rungs) result << "rung." << component << '=' << level << '\n';
        for (const auto& [block, view] : views) result << "view." << block << '=' << view << '\n';
        result.flush();
        if (!result) {
            std::cerr << "kalam-vp-sim: cannot write the result file\n";
            return 3;
        }
        return 0;
    } catch (const usage_error& error) {
        std::cerr << "kalam-vp-sim: " << error.what() << '\n';
        return 2;
    } catch (const refusal& error) {
        console.flush();
        std::cerr << "kalam-vp-sim: refused: " << one_line(error.what()) << '\n';
        return 3;
    } catch (const std::exception& error) {
        console.flush();
        std::cerr << "kalam-vp-sim: failed: " << one_line(error.what()) << '\n';
        return 4;
    }
}
