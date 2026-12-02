// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : identity_test.cpp
// Created     : 2026-11-14
// Description : Configuration identity from the generated manifest to the views.
// =============================================================================
// Configuration identity end to end (C6.5, A7): the generated manifest gives the identity, the
// platform passes it to the view, and every statistics record carries it. Built twice: against
// the default generated headers and against a variant generated at configure time.
// KALAM_TEST_EXPECT_VARIANT is set by hand per build, independently of the manifest.
#include "gpio_bench.hpp"

#include <kalam/regs/generated/banks.hpp>

#include <cci/utils/broker.h>

#include <memory>
#include <sstream>

#if !defined(KALAM_TEST_EXPECT_VARIANT) || !defined(KALAM_TEST_DEFAULT_REGMAP_SHA256)
#error "configure tests/ip with CMake"
#endif

using namespace sc_core;
using namespace kalam::ip;
using namespace kalam::test;
namespace D = kalam::regs::generated;

namespace {

struct bench : sc_module {
    sticky_fault_sink faults;
    std::unique_ptr<gpio::ut> gpio0;
    initiator cpu{"cpu"};
    bench(sc_module_name n, const config_identity& id) : sc_module(n) {
        gpio0 = std::make_unique<gpio::ut>("gpio0", D::soc_gpio0, id, faults);
        cpu.socket.bind(gpio0->socket);
    }
    std::string stats() const {
        std::ostringstream o;
        gpio0->write_stats(o);
        return o.str();
    }
};

bool has(const std::string& s, const std::string& want) {
    if (s.find(want) != std::string::npos) return true;
    std::fprintf(stderr, "  missing %s in %s\n", want.c_str(), s.c_str());
    return false;
}

} // namespace

int sc_main(int argc, char** argv) {
    cci::cci_register_broker(new cci_utils::broker("Kalam IP test broker"));
    sc_report_handler::set_actions(SC_ERROR, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);

    const config_identity id = manifest_identity();
    bench good("good", id);
    bench missing("missing", config_identity{});
    bench short_id("short_id", config_identity{id.label, id.config_sha256.substr(0, 8), id.variant});
    bench upper("upper", config_identity{id.label, "A" + id.config_sha256.substr(1), id.variant});
    sc_start(SC_ZERO_TIME);

    add_case("Manifest identity matches the generated header this build compiled against", [&] {
        CHECK_EQ(id.label, std::string(D::label));
        CHECK_EQ(id.config_sha256, std::string(D::config_sha256));
        CHECK_EQ(id.variant, KALAM_TEST_EXPECT_VARIANT != 0);
        // The GPIO core library is compiled against the default register map; a variant that
        // changes it would need its own build of the core.
        CHECK_EQ(std::string(D::regmap_sha256), std::string(KALAM_TEST_DEFAULT_REGMAP_SHA256));
    });
    add_case("C6.5: the statistics record carries the platform's configuration identity", [&] {
        CHECK(good.gpio0->refusals().empty());
        good.gpio0->reset();
        good.cpu.write(0x00, 0x5);
        const auto s = good.stats();
        const std::string want = KALAM_TEST_EXPECT_VARIANT
                                     ? "variant " + std::string(D::config_sha256).substr(0, 8)
                                     : std::string("spec-default");
        CHECK(has(s, "\"config\":\"" + want + "\""));
        CHECK(has(s, "\"label\":\"" + std::string(D::label) + "\""));
        CHECK(has(s, "\"config_sha256\":\"" + std::string(D::config_sha256) + "\""));
        if (KALAM_TEST_EXPECT_VARIANT) CHECK(s.find("spec-default") == std::string::npos);
    });
    add_case("A missing or malformed identity is refused and never reported as spec-default", [&] {
        for (const bench* b : {&missing, &short_id, &upper}) {
            CHECK_EQ(b->gpio0->refusals().size(), 1u);
            if (!b->gpio0->refusals().empty())
                CHECK(b->gpio0->refusals()[0].find("configuration identity refused") !=
                      std::string::npos);
            const auto s = b->stats();
            CHECK(has(s, "\"config\":\"unidentified\""));
            CHECK(s.find("spec-default") == std::string::npos);
        }
    });
    return run_all(argc > 1 ? argv[1] : "");
}
