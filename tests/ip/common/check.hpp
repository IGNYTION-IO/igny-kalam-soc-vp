// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : check.hpp
// Created     : 2026-11-14
// Description : Minimal test support: named cases and non-zero exit on failure.
// =============================================================================
// Minimal test support for the IP tests: named cases, checks that keep going, a non-zero exit.
#pragma once
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace kalam::test {

struct registry {
    std::vector<std::pair<std::string, std::function<void()>>> cases;
    int failures = 0;
    std::string current;
    static registry& get() {
        static registry r;
        return r;
    }
};

inline void fail(const char* file, int line, const std::string& what) {
    auto& r = registry::get();
    ++r.failures;
    std::fprintf(stderr, "FAIL [%s] %s:%d: %s\n", r.current.c_str(), file, line, what.c_str());
}

template <typename T>
void show(std::ostream& o, const T& v) {
    if constexpr (std::is_enum_v<T>) o << static_cast<long long>(v);
    else if constexpr (std::is_integral_v<T>) o << "0x" << std::hex << +v << std::dec;
    else o << v;
}

template <typename A, typename B>
void check_eq(const A& a, const B& b, const char* ea, const char* eb, const char* file, int line) {
    if (!(a == b)) {
        std::ostringstream o;
        o << ea << " == " << eb << " (got ";
        show(o, a);
        o << ", expected ";
        show(o, b);
        o << ")";
        fail(file, line, o.str());
    }
}

struct add_case {
    add_case(const char* name, std::function<void()> f) {
        registry::get().cases.emplace_back(name, std::move(f));
    }
};

// Runs every case whose name contains `filter` (all when empty); returns the process exit code.
inline int run_all(const char* filter = "") {
    auto& r = registry::get();
    int ran = 0;
    for (auto& c : r.cases) {
        if (*filter && c.first.find(filter) == std::string::npos) continue;
        r.current = c.first;
        const int before = r.failures;
        try {
            c.second();
        } catch (const std::exception& x) { // a failed check of this case; the next cases still run
            fail(__FILE__, __LINE__, std::string("the case ended early: ") + x.what());
        }
        ++ran;
        std::printf("%s %s\n", r.failures == before ? "ok  " : "FAIL", c.first.c_str());
    }
    std::printf("%d case(s), %d failed check(s)\n", ran, r.failures);
    return r.failures == 0 && ran > 0 ? 0 : 1;
}

} // namespace kalam::test

#define KT_CAT2(a, b) a##b
#define KT_CAT(a, b) KT_CAT2(a, b)
#define TEST_CASE(name)                                                                            \
    static void KT_CAT(kt_case_, __LINE__)();                                                      \
    static ::kalam::test::add_case KT_CAT(kt_reg_, __LINE__)(name, &KT_CAT(kt_case_, __LINE__));   \
    static void KT_CAT(kt_case_, __LINE__)()
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) ::kalam::test::fail(__FILE__, __LINE__, #cond);                               \
    } while (0)
#define CHECK_EQ(a, b) ::kalam::test::check_eq((a), (b), #a, #b, __FILE__, __LINE__)
