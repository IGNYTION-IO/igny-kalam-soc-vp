// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : main.cpp
// Created     : 2026-11-14
// Description : Readiness probe: CCI parameters, broker presets and a SystemC process.
// =============================================================================
// Readiness only: actual CCI parameters, broker presets and a scheduled SystemC process.
#include <systemc>
#include <cci_configuration>
#include <charconv>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <link.h>
#include <map>
#include <stdexcept>
#include <string>

static_assert(SC_VERSION_MAJOR==3 && SC_VERSION_MINOR==0 && SC_VERSION_PATCH==2);
static_assert(CCI_VERSION_MAJOR==1 && CCI_VERSION_MINOR==0 && CCI_VERSION_PATCH==2);

namespace fs=std::filesystem;
struct libraries { std::map<std::string,fs::path> paths; bool duplicate=false; };
int loaded_library(dl_phdr_info* info,std::size_t,void* opaque) {
    auto& found=*static_cast<libraries*>(opaque);
    const std::string name=fs::path(info->dlpi_name).filename();
    const char* kind=name.rfind("libsystemc",0)==0?"systemc":name.rfind("libcci",0)==0?"cci":nullptr;
    if (kind) {
        std::error_code error;
        auto path=fs::canonical(info->dlpi_name,error);
        if (error || !found.paths.emplace(kind,path).second) found.duplicate=true;
    }
    return 0;
}
libraries check_libraries() {
    libraries found;
    dl_iterate_phdr(loaded_library,&found);
    const fs::path sdk=fs::canonical(KALAM_EXPECTED_SDK);
    const std::map<std::string,fs::path> expected={
        {"systemc",fs::canonical(sdk/"lib/libsystemc.so.3.0.2")},
        {"cci",fs::canonical(sdk/"lib/libcci.so.1.0.2")}};
    if (found.duplicate || found.paths!=expected) {
        for (const auto& [kind,path]:found.paths) std::cerr << "LOADED " << kind << '=' << path << '\n';
        throw std::runtime_error("G1_RUNTIME_LIBRARY_REFUSED: loaded CCI/kernel is outside the pinned SDK");
    }
    return found;
}
struct probe : sc_core::sc_module {
    cci::cci_param<int> value;
    cci::cci_param<std::string> label;
    bool ran=false;
    int observed=-1;
    explicit probe(sc_core::sc_module_name name)
        :sc_module(name),value("value",3),label("label","default") { SC_THREAD(sample); }
    void sample() { wait(1,sc_core::SC_NS); observed=value.get_value(); ran=true; }
};

int sc_main(int argc,char* argv[]) {
    try {
        int preset=7;
        bool misnamed=false;
        for (int i=1;i<argc;++i) {
            const std::string arg=argv[i];
            if (arg=="--misnamed-preset") misnamed=true;
            else if (arg=="--value" && i+1<argc) {
                const std::string text=argv[++i];
                const auto result=std::from_chars(text.data(),text.data()+text.size(),preset);
                if (result.ec!=std::errc{} || result.ptr!=text.data()+text.size())
                    throw std::runtime_error("G1_ARGUMENT_REFUSED: integer required");
            } else throw std::runtime_error("G1_ARGUMENT_REFUSED: unknown option");
        }
        const auto loaded=check_libraries();
        if (std::string(SC_VERSION)!="3.0.2-Accellera" || std::string(CCI_VERSION)!="1.0.2-Accellera" ||
            sc_core::sc_version_major!=3 || sc_core::sc_version_minor!=0 || sc_core::sc_version_patch!=2)
            throw std::runtime_error("G1_VERSION_REFUSED");
        cci::cci_register_broker(new cci_utils::broker("Kalam readiness broker"));
        auto broker=cci::cci_get_global_broker(cci::cci_originator("sc_main"));
        broker.set_preset_cci_value(misnamed?"probe.typo":"probe.value",cci::cci_value(preset));
        broker.set_preset_cci_value("probe.label",cci::cci_value::from_json("\"cci-json\""));
        probe module("probe");
        const auto unconsumed=broker.get_unconsumed_preset_values();
        if (!unconsumed.empty()) {
            for (const auto& item:unconsumed) std::cerr << "UNCONSUMED_PRESET " << item.first << '\n';
            std::cerr << "G1_PRESET_REFUSED time=" << sc_core::sc_time_stamp() << '\n';
            return 3;
        }
        if (module.value.get_value()!=preset || module.label.get_value()!="cci-json")
            throw std::runtime_error("G1_VALUE_MISMATCH: preset not applied before elaboration");
        sc_core::sc_start(2,sc_core::SC_NS);
        const auto elapsed=sc_core::sc_time_stamp()/sc_core::sc_time(1,sc_core::SC_NS);
        if (!module.ran || module.observed!=preset || elapsed!=2 || module.value.get_cci_value().to_json()!=std::to_string(preset))
            throw std::runtime_error("G1_VALUE_MISMATCH: scheduled consumer did not observe the preset");
        std::cout << "{\"result\":\"G1_PASS\",\"sc_header_version\":" << std::quoted(SC_VERSION)
                  << ",\"sc_runtime_version\":" << std::quoted(sc_core::sc_version())
                  << ",\"cci_header_version\":" << std::quoted(CCI_VERSION)
                  << ",\"value\":" << module.observed << ",\"label\":" << std::quoted(module.label.get_value())
                  << ",\"time_ns\":" << elapsed << ",\"unconsumed\":" << unconsumed.size()
                  << ",\"libraries\":{\"systemc\":" << std::quoted(loaded.paths.at("systemc").string())
                  << ",\"cci\":" << std::quoted(loaded.paths.at("cci").string()) << "}}\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
