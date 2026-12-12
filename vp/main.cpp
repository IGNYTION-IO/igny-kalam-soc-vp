// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-12-02
// Description : Simulator entry point: run a staged IMEM image on the UT or LT platform to EXIT.
// =============================================================================
// kalam-vp-sim --rung ut|lt --budget N --image FILE --console FILE --result FILE [--quantum 1]
//              [--set NAME JSON]... [--endpoint FILE]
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
// --set presets one CCI parameter, its value written as JSON. In a build with the GDB driver,
// --set soc.debug0.enabled true (with soc.debug0.port and soc.debug0.wait_for_client) starts the
// GDB server, and needs --endpoint FILE; --endpoint without it is refused. When a debugger can
// connect, FILE gets one line, 127.0.0.1:<port>, written once and whole: to a new staging file of
// its own beside FILE (FILE.XXXXXX), then renamed to FILE. The driver serves the debugger and
// returns the run's final report, which is written as for a plain run. Nothing is written about
// the endpoint on stdout or stderr.
// Exit status: 0 when a result was written, 2 for bad arguments, 3 when the platform refused
// the configuration or the image before any instruction ran, 4 when the run itself went wrong.
#include "live_channel.hpp"
#include <kalam/devices/board.hpp>
#include <kalam/platform/debug_session.hpp>
#include <kalam/platform/decoded_platform.hpp>
#ifdef KALAM_HAS_GDB_DRIVER
#include <kalam/debug/gdb_driver.hpp>
#endif
#if defined(KALAM_HAS_RTL_ALU_ADDER) || defined(KALAM_HAS_RTL_BR_CMP) || defined(KALAM_HAS_RTL_ALU) || \
    defined(KALAM_HAS_RTL_IMM_GEN)
#include <kalam/verilator/core_blocks.hpp>
#endif
#include <cci/utils/broker.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace P = kalam::platform;
namespace D = kalam::devices;
namespace V = kalam::vp;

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
    if (used != text.size() || text.empty() || text.find_first_not_of("0123456789") != std::string::npos) throw usage_error(std::string("invalid ") + what);
    return value;
}

D::button_press parse_press(const std::string& text) {
    const auto cut = text.find(':');
    if (cut == std::string::npos) throw usage_error("--press takes CYCLE:PIN");
    const auto pin = number(text.substr(cut + 1), "--press pin");
    if (pin >= D::board_pins) throw usage_error("--press pin must be 0 to 7");
    return {number(text.substr(0, cut), "--press cycle"), static_cast<unsigned>(pin)};
}

P::decoded_platform& chip() {
    auto* soc = dynamic_cast<P::decoded_platform*>(sc_core::sc_find_object("soc"));
    if (!soc) throw std::logic_error("the simulator did not construct soc");
    return *soc;
}

template<class Gpio>
void bind_board(D::board& board, Gpio& gpio) {
    gpio.pins_out.bind(board);
    board.pins_in.bind(gpio.pins_in);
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

// The checks that run when elaboration ends refuse from the first advance: the session finishes
// as failed before the CPU exists, with the reason in the detail.
bool refused_at_elaboration(const P::debug_session_report& report) {
    return report.phase == P::session_phase::finished && report.completion == P::session_completion::failed &&
           !report.stop && !report.cpu;
}

#ifdef KALAM_HAS_GDB_DRIVER
// The endpoint file is written whole to a staging file this run creates beside it (mkstemp: a new,
// unique name) and renamed, so a reader finds no file or the whole line. A file that cannot be
// written refuses the run; only the staging file, if one was made, is removed, and nothing is left
// at FILE.
void write_endpoint(const std::string& path, const P::debug_endpoint& endpoint) {
    std::string staging = path + ".XXXXXX";
    const int descriptor = ::mkstemp(staging.data());
    if (descriptor < 0) {
        throw kalam::debug::gdb_startup_refused("cannot write the debugger endpoint file " + path);
    }
    const std::string line = endpoint.address + ':' + std::to_string(endpoint.port) + '\n';
    bool written = ::write(descriptor, line.data(), line.size()) == static_cast<ssize_t>(line.size());
    written = ::close(descriptor) == 0 && written;
    if (!written || std::rename(staging.c_str(), path.c_str()) != 0) {
        ::unlink(staging.c_str());
        throw kalam::debug::gdb_startup_refused("cannot write the debugger endpoint file " + path);
    }
}
#endif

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
    std::vector<D::button_press> presses;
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
            if (key == "--press" && i + 1 < argc) {
                presses.push_back(parse_press(argv[i + 1]));
                i += 2;
                continue;
            }
            static const char* known[] = {"--rung",   "--budget",  "--image",   "--console",
                                          "--result", "--quantum", "--endpoint",
                                          "--board-events", "--live-fd", "--speed"};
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
        if (options.count("--live-fd") && options.count("--endpoint"))
            throw usage_error("the live socket cannot be used with the GDB server");
    } catch (const usage_error& error) {
        std::cerr << "kalam-vp-sim: " << error.what() << '\n';
        return 2;
    }

    const auto rung = options["--rung"] == "ut" ? kalam::cpu::rung::ut : kalam::cpu::rung::lt;
    std::ofstream console(options["--console"], std::ios::binary | std::ios::trunc);
    try {
        const auto budget = number(options["--budget"], "--budget");
        auto words = read_image(options["--image"]);
        const auto speed = options.count("--speed") ? number(options["--speed"], "--speed") : 0;
        std::ofstream events;
        if (options.count("--board-events")) {
            events.open(options["--board-events"], std::ios::trunc);
            if (!events) throw usage_error("cannot write the board events file");
        }
        std::optional<V::live_channel> live;
        std::optional<V::live_console_buffer> live_buffer;
        std::ostream live_output(nullptr);
        if (options.count("--live-fd")) {
            const auto fd = number(options["--live-fd"], "--live-fd");
            if (fd > std::numeric_limits<int>::max()) throw usage_error("invalid live socket descriptor");
            live.emplace(static_cast<int>(fd));
            live_buffer.emplace(*console.rdbuf(), *live);
            live_output.rdbuf(&*live_buffer);
            live_output.exceptions(std::ios::badbit | std::ios::failbit);
        }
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
        std::unique_ptr<kalam::cpu::alu_rtl> alu;
        std::unique_ptr<kalam::cpu::imm_gen_rtl> imm_gen;
#ifdef KALAM_HAS_RTL_ALU_ADDER
        adder = kalam::rtl::make_alu_adder();
#endif
#ifdef KALAM_HAS_RTL_BR_CMP
        comparator = kalam::rtl::make_br_cmp();
#endif
#ifdef KALAM_HAS_RTL_ALU
        alu = kalam::rtl::make_alu();
#endif
#ifdef KALAM_HAS_RTL_IMM_GEN
        imm_gen = kalam::rtl::make_imm_gen();
#endif
#ifdef KALAM_HAS_GDB_DRIVER
        // Made once the presets are in, before the session: it owns the soc.debug0 parameters and
        // binds its socket only when enabled. It outlives the session.
        std::optional<kalam::debug::gdb_driver> gdb;
#endif
        V::cycle_pacer pacer(speed);
        std::vector<unsigned> live_presses;
        bool stopped_by_user = false;
        std::unique_ptr<D::board> board;
        std::unique_ptr<P::debug_session> session;
        std::map<std::string, std::string> rungs, views;
        try {
            P::debug_session_plan plan{rung, budget, false, {}};
#ifdef KALAM_HAS_GDB_DRIVER
            gdb.emplace();
            if (gdb->enabled() && !options.count("--endpoint"))
                throw refusal("the GDB server needs --endpoint FILE");
            if (!gdb->enabled() && options.count("--endpoint"))
                throw refusal("--endpoint needs the GDB server (soc.debug0.enabled)");
            plan = gdb->configure(plan);
#else
            if (options.count("--endpoint"))
                throw refusal("--endpoint needs the GDB server, and this simulator was built without it");
#endif
            session = P::debug_session::make(plan, live ? live_output : console);
            if (events.is_open() || live || !presses.empty()) {
                auto& soc = chip();
                const auto& period = soc.domain.period();
                board = std::make_unique<D::board>(
                    "board0", rung == kalam::cpu::rung::lt, period,
                    [&](auto cycle, auto out, auto oe) {
                        if (live) live->gpio(cycle, out, oe);
                        if (events.is_open())
                            events << "kalam-vp: gpio cycle=" << cycle << " out=0x"
                                   << std::hex << std::setw(2) << std::setfill('0') << unsigned(out)
                                   << " oe=0x" << std::setw(2) << unsigned(oe) << std::dec << '\n';
                    },
                    [&](auto press) {
                        if (live) live->press(press.cycle, press.pin);
                        if (events.is_open())
                            events << "kalam-vp: press cycle=" << press.cycle << " pin=" << press.pin << '\n';
                    });
                auto& gpio = soc.peripheral_view("soc.gpio0");
                if (rung == kalam::cpu::rung::ut) bind_board(*board, dynamic_cast<kalam::ip::gpio::ut&>(gpio));
                else bind_board(*board, dynamic_cast<kalam::ip::gpio::lt&>(gpio));
                for (const auto press : presses) board->schedule(press);
                soc.domain.observe_publication([&](auto cycle, const auto&) {
                    for (const auto pin : live_presses) board->schedule({cycle, pin});
                    live_presses.clear();
                    board->start_cycle(cycle);
                });
            }
            if (board || speed) {
                auto& domain = chip().domain;
                domain.attach([&](auto edge, const auto&) {
                    if (board) board->settle(edge);
                    auto service = [&] {
                        if (!live) return true;
                        live->receive(live_presses);
                        if (live->quit() && !domain.stop_requested()) {
                            stopped_by_user = true;
                            domain.request_stop(0);
                        }
                        return !live->quit();
                    };
                    if (live) live->status(edge);
                    // A batch bounds how far an unpaced service can get ahead of wall time.
                    if (pacer.due(edge) && service()) pacer.pace(edge, service);
                });
            }
            for (const auto& [component, level] : parameters(broker, "soc.", ".abstraction"))
                rungs["soc." + component] = level;
            views = parameters(broker, "soc.cpu0.core.", ".view");
            session->stage_imem(std::move(words));
            session->bind_blocks(adder.get(), comparator.get(), alu.get(), imm_gen.get());
        } catch (const std::exception& error) {
            throw refusal(error.what());
        }
        P::debug_session_report report;
        bool attached = false;
#ifdef KALAM_HAS_GDB_DRIVER
        attached = gdb->enabled();
        if (attached) {
            // The driver advances the session; a refusal up to the attach stop (an occupied port,
            // the attach stop not reached, an endpoint file that cannot be written) is the
            // configuration's, a later failure (a debugger's kill among them) the run's.
            try {
                const std::string endpoint_file = options["--endpoint"];
                report = gdb->run(*session, std::cerr,
                                  [&](const P::debug_endpoint& endpoint) { write_endpoint(endpoint_file, endpoint); });
            } catch (const kalam::debug::gdb_startup_refused& error) {
                throw refusal(error.what());
            }
            if (refused_at_elaboration(report))
                throw refusal(report.detail.empty() ? "the platform refused the configuration" : report.detail);
        }
#endif
        if (!attached) {
            no_stops sink;
            // A plain run settles in a bounded number of advances; a parked session is a driver error.
            for (std::uint64_t step = 0;; ++step) {
                session->advance(sink);
                report = session->report();
                if (step == 0 && refused_at_elaboration(report))
                    throw refusal(report.detail.empty() ? "the platform refused the configuration" : report.detail);
                if (report.phase != P::session_phase::running) break;
                if (step > budget) throw std::runtime_error("the session kept running past the cycle budget");
            }
        }
        if (report.phase != P::session_phase::finished)
            throw std::runtime_error(attached ? "the GDB driver returned before the session finished"
                                              : "the session parked during a plain run");
        if (report.cpu && !stopped_by_user && !attached)
            pacer.pace(report.cpu->cycles, [] { return true; });
        if (events.is_open()) {
            events.flush();
            if (!events) throw std::runtime_error("cannot write the board events file");
        }
        console.flush();

        std::ofstream result(options["--result"], std::ios::trunc);
        if (stopped_by_user && report.completion == P::session_completion::exited)
            result << "completion=stopped\n";
        else switch (report.completion) {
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
        if (board) {
            result << "inputs=";
            const char* separator = "";
            for (const auto press : board->applied()) {
                result << separator << press.cycle << ':' << press.pin;
                separator = ",";
            }
            result << '\n';
        }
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
