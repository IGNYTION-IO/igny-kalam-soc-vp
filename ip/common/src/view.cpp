// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : view.cpp
// Created     : 2026-11-14
// Description : SystemC/TLM views around an IP's functional core.
// =============================================================================
// SystemC/TLM views around an IP's functional core (Kalam IP contract 3).
#include <kalam/ip/view.hpp>

#include <algorithm>
#include <cstdio>
#include <ostream>
#include <sstream>

namespace kalam::ip {

using namespace sc_core;

namespace {

const char* response_name(tlm::tlm_response_status s) {
    switch (s) {
    case tlm::TLM_OK_RESPONSE: return "OK";
    case tlm::TLM_ADDRESS_ERROR_RESPONSE: return "ADDRESS_ERROR";
    case tlm::TLM_BURST_ERROR_RESPONSE: return "BURST_ERROR";
    case tlm::TLM_COMMAND_ERROR_RESPONSE: return "COMMAND_ERROR";
    default: return "GENERIC_ERROR";
    }
}

access_status::category category_of(access_outcome o) {
    switch (o) {
    case access_outcome::ok: return access_status::category::ok;
    case access_outcome::hole: return access_status::category::hole;
    case access_outcome::undefined_subword: return access_status::category::undefined;
    case access_outcome::blocked: return access_status::category::blocked;
    case access_outcome::initiator_contract: return access_status::category::initiator_contract;
    case access_outcome::model_fault: return access_status::category::model_fault;
    }
    return access_status::category::model_fault;
}

void json_string(std::ostream& o, const std::string& s) {
    o << '"';
    for (const char c : s) {
        if (c == '"' || c == '\\') o << '\\' << c;
        else if (static_cast<unsigned char>(c) < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            o << buf;
        } else o << c;
    }
    o << '"';
}

} // namespace

// ---- view_base ------------------------------------------------------------------------------

bool config_identity::well_formed() const {
    if (label.empty() || config_sha256.size() != 64) return false;
    for (const char c : config_sha256)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

std::string config_identity::config_field() const {
    if (!well_formed()) return "unidentified";
    return variant ? "variant " + config_sha256.substr(0, 8) : "spec-default";
}

view_base::view_base(sc_module_name name, const char* ip, const char* rung,
                     const config_identity& identity, clocked_core& core,
                     const control_frame& frame, fault_sink& faults, std::uint64_t period_ticks)
    : sc_module(name), socket("socket"), abstraction("abstraction", std::string(rung)),
      trace_tx("trace_tx", false),
      engine_(std::string(sc_module::name()), core, frame, faults, *this, period_ticks),
      faults_(faults), ip_(ip), rung_(rung), identity_(identity) {
    socket.register_b_transport(this, &view_base::b_transport);
    socket.register_transport_dbg(this, &view_base::transport_dbg);
    describe_param(abstraction, {"sim", "VP", "ut,lt", "model-only",
                                 "Selects the timing view; never changes the chip",
                                 "ut | lt (cx and rtl are not implemented)"});
    describe_param(trace_tx, {"sim", "VP", "ut,lt", "model-only",
                              "One trace line per bus access; never changes the chip",
                              "true | false"});
    own_param(abstraction);
    own_param(trace_tx);
}

void view_base::refuse_config(const std::string& param, const std::string& value,
                              const std::string& allowed, const char* klass,
                              const std::string& reason) {
    refuse_config(param + " = " + value + " refused (class " + klass + ", allowed " + allowed +
                  "): " + reason);
}

void view_base::refuse_config(const std::string& message) {
    refusals_.push_back(message);
    SC_REPORT_ERROR("kalam/config/refused", message.c_str());
}

std::vector<std::string> view_base::config_lines() const {
    std::vector<std::string> lines;
    for (const auto* p : params_) {
        const auto md = p->get_metadata();
        std::string klass = "?";
        if (md.has_entry("class")) {
            // CCI keeps each metadata entry as [value, description].
            const auto entry = md.at("class");
            if (entry.is_list() && entry.get_list().size() > 0 && entry.get_list()[0].is_string())
                klass = entry.get_list()[0].get_string();
            else if (entry.is_string())
                klass = entry.get_string();
        }
        lines.push_back(p->name() + std::string(" = ") + p->get_cci_value().to_json() +
                        " (class " + klass + ", default " +
                        p->get_default_cci_value().to_json() + ", " +
                        (p->is_default_value() ? "unchanged" : "changed") + ")");
    }
    return lines;
}

void view_base::end_of_elaboration() {
    // Every value is final here: presets, constructor values and any write made during
    // elaboration. Validate once, then lock (C5.5), so no later write can contradict the core.
    const std::string a = abstraction.get_value();
    if (a != rung_) {
        const bool known = a == "ut" || a == "lt" || a == "cx" || a == "rtl";
        refuse_config(abstraction.name(), a, "ut | lt", "sim",
                      known ? "this instance was built as the " + std::string(rung_) +
                                  " view; the " + a + " view is not implemented here"
                            : "unknown abstraction");
    }
    if (!identity_.well_formed())
        refuse_config(std::string(name()) +
                      ": configuration identity refused: the platform must supply the generated "
                      "label and the full 64-hex config_sha256 (A7)");
    std::vector<std::string> why;
    validate_params(why);
    for (const auto& w : why) refuse_config(w);
    for (auto* p : params_) p->lock(this);

    const std::string type = std::string("kalam/ip/") + ip_ + "/config";
    for (const auto& l : config_lines()) SC_REPORT_INFO_VERB(type.c_str(), l.c_str(), SC_MEDIUM);
}

void view_base::deviation(const std::string& id, const std::string& detail) {
    if (!fired_.insert(id).second) return;
    deviations_.push_back(id);
    const std::string msg = std::string(name()) + ": " + id + ": " + detail;
    const std::string type = std::string("kalam/ip/") + ip_ + "/deviation";
    SC_REPORT_INFO_VERB(type.c_str(), msg.c_str(), SC_MEDIUM);
}

void view_base::model_fault(const char* code, const std::string& detail) {
    engine_.report_fault(fault_kind::model_fault, code, detail, engine_.applied());
}

void view_base::deliver(const output_record& r) {
    sc_time delay;
    if (!record_delay(r, delay)) {
        model_fault("negative-delay", "output record for edge " + std::to_string(r.edge) +
                                          " would be delivered after its edge time");
        return;
    }
    log_.push_back({r, sc_time_stamp() + delay});
    deliver_to_devices(r, delay);
}

void view_base::diagnostic(severity s, const char* code, const std::string& message) {
    const std::string type = std::string("kalam/ip/") + ip_ + "/" + code;
    const std::string msg = std::string(name()) + ": " + message;
    if (s == severity::info) SC_REPORT_INFO_VERB(type.c_str(), msg.c_str(), SC_MEDIUM);
    else SC_REPORT_ERROR(type.c_str(), msg.c_str());
}

void view_base::b_transport(tlm::tlm_generic_payload& gp, sc_time& delay) {
    access_status* status = nullptr;
    gp.get_extension(status);
    const std::uint64_t cycle = access_cycle(delay);
    access_result r;
    tlm::tlm_response_status response = tlm::TLM_OK_RESPONSE;

    const unsigned len = gp.get_data_length();
    const unsigned char* be = gp.get_byte_enable_ptr();
    const unsigned be_len = gp.get_byte_enable_length();
    const bool is_read = gp.get_command() == tlm::TLM_READ_COMMAND;

    auto contract = [&](const char* code, const std::string& detail, tlm::tlm_response_status s) {
        engine_.report_fault(fault_kind::initiator_contract, code, detail, cycle);
        r.outcome = access_outcome::initiator_contract;
        r.code = code;
        response = s;
    };

    if (gp.get_command() == tlm::TLM_IGNORE_COMMAND) {
        contract("ignore-command", "TLM_IGNORE_COMMAND is not a bus access",
                 tlm::TLM_COMMAND_ERROR_RESPONSE);
    } else if (gp.get_streaming_width() != len) {
        contract("streaming-width", "streaming width differs from data length",
                 tlm::TLM_BURST_ERROR_RESPONSE);
    } else if (!gp.get_data_ptr() || len == 0 || len > 4 || gp.get_address() > 0xffffffffull ||
               (be && be_len == 0)) {
        contract("malformed-access", "data pointer, length or address outside the bus contract",
                 tlm::TLM_ADDRESS_ERROR_RESPONSE);
    } else {
        std::uint8_t enables = 0;
        for (unsigned i = 0; i < len; ++i)
            if (!be || be[i % be_len] == TLM_BYTE_ENABLED) enables |= std::uint8_t(1u << i);
        std::uint32_t wdata = 0;
        unsigned char* data = gp.get_data_ptr();
        for (unsigned i = 0; i < len; ++i) wdata |= std::uint32_t(data[i]) << (8 * i);
        r = bus_access(is_read, static_cast<std::uint32_t>(gp.get_address()), len, enables, wdata,
                       cycle);
        switch (r.outcome) {
        case access_outcome::ok:
        case access_outcome::hole:
            // A disabled byte of a read is the initiator's and stays untouched (TLM-2.0 byte
            // enables); peripherals refuse partial enables before this point.
            if (is_read)
                for (unsigned i = 0; i < len; ++i)
                    if (enables & (1u << i)) data[i] = (r.rdata >> (8 * i)) & 0xff;
            response = tlm::TLM_OK_RESPONSE;
            break;
        case access_outcome::initiator_contract:
            response = r.code && std::string(r.code) == "malformed-access"
                           ? tlm::TLM_ADDRESS_ERROR_RESPONSE
                           : tlm::TLM_GENERIC_ERROR_RESPONSE;
            break;
        default:
            response = tlm::TLM_GENERIC_ERROR_RESPONSE;
            break;
        }
    }
    gp.set_response_status(response);
    if (status) {
        status->result = category_of(r.outcome);
        status->code = r.code ? r.code : "";
        status->question = r.question ? r.question : "";
    }
    trace_line(gp, delay, cycle, r);
    observe_access(is_read, r);
    after_access();
}

access_result view_base::bus_access(bool is_read, std::uint32_t offset, unsigned length,
                                   std::uint8_t enables, std::uint32_t wdata,
                                   std::uint64_t cycle) {
    return engine_.access(is_read ? regs::op::read : regs::op::write, offset, length, enables,
                          wdata, cycle);
}

unsigned int view_base::transport_dbg(tlm::tlm_generic_payload& gp) {
    const std::uint64_t cycle = access_cycle(SC_ZERO_TIME);
    const unsigned len = gp.get_data_length();
    if (gp.get_command() == tlm::TLM_WRITE_COMMAND && !engine_.accepts_debug_write()) {
        engine_.debug_write_refused(cycle);
        return 0;
    }
    const bool is_write = gp.get_command() == tlm::TLM_WRITE_COMMAND;
    const unsigned char* be = gp.get_byte_enable_ptr();
    const unsigned be_len = gp.get_byte_enable_length();
    if ((!is_write && gp.get_command() != tlm::TLM_READ_COMMAND) || !gp.get_data_ptr() ||
        len == 0 || len > 4 || gp.get_address() > 0xffffffffull || (be && be_len == 0)) {
        if (is_write)
            engine_.report_fault(fault_kind::initiator_contract, "malformed-debug-write",
                                 "debug write payload outside the bus contract", cycle);
        return 0;
    }
    std::uint8_t enables = 0;
    for (unsigned i = 0; i < len; ++i)
        if (!be || be[i % be_len] == TLM_BYTE_ENABLED) enables |= std::uint8_t(1u << i);
    if (is_write) {
        std::uint32_t wdata = 0;
        const unsigned char* data = gp.get_data_ptr();
        for (unsigned i = 0; i < len; ++i) wdata |= std::uint32_t(data[i]) << (8 * i);
        return engine_.debug_write(static_cast<std::uint32_t>(gp.get_address()), len, enables,
                                   wdata, cycle)
                   ? len
                   : 0;
    }
    const auto r = engine_.debug_read(static_cast<std::uint32_t>(gp.get_address()), len, enables,
                                      cycle);
    if (!r.transferred) return 0;
    unsigned char* data = gp.get_data_ptr();
    for (unsigned i = 0; i < len; ++i)
        if (enables & (1u << i)) data[i] = (r.value >> (8 * i)) & 0xff; // disabled: untouched
    return len;
}

void view_base::trace_line(const tlm::tlm_generic_payload& gp, const sc_time& delay,
                           std::uint64_t cycle, const access_result& r) {
    if (!trace_ || !trace_tx.get_value()) return;
    const auto& map = engine_.core().bus();
    const char* entry = map.entry_name(r.id);
    std::uint32_t value = 0;
    const unsigned char* data = gp.get_data_ptr();
    if (data)
        for (unsigned i = 0; i < gp.get_data_length() && i < 4; ++i)
            value |= std::uint32_t(data[i]) << (8 * i);
    char buf[160];
    std::snprintf(buf, sizeof buf, " %s %c +0x%02llx %s 0x%08x %s", name(),
                  gp.is_read() ? 'R' : 'W', static_cast<unsigned long long>(gp.get_address()),
                  entry ? entry : "-", value,
                  response_name(gp.get_response_status()));
    *trace_ << time_label(delay) << ' ' << cycle << buf;
    if (r.code) *trace_ << ' ' << r.code;
    *trace_ << '\n';
}

void view_base::write_stats(std::ostream& o) const {
    const auto& s = engine_.stats();
    const auto& map = engine_.core().bus();
    const std::size_t entries = map.entry_count();
    o << "{\"instance\":";
    json_string(o, name());
    o << ",\"ip\":";
    json_string(o, ip_);
    o << ",\"rung\":";
    json_string(o, rung_);
    o << ",\"config\":";
    json_string(o, identity_.config_field());
    o << ",\"label\":";
    json_string(o, identity_.label);
    o << ",\"config_sha256\":";
    json_string(o, identity_.config_sha256);
    o << ",\"deviations\":[";
    for (std::size_t i = 0; i < deviations_.size(); ++i) {
        if (i) o << ',';
        json_string(o, deviations_[i]);
    }
    o << "],\"stats\":{\"reads\":" << s.reads << ",\"writes\":" << s.writes
      << ",\"holes\":" << s.holes << ",\"undefined_accesses\":" << s.undefined_accesses
      << ",\"blocked_accesses\":" << s.blocked_accesses
      << ",\"contract_errors\":" << s.contract_errors << ",\"model_faults\":" << s.model_faults
      << ",\"cancelled_by_reset\":" << s.reset_cancels << ",\"lt_input_skew\":" << s.input_skew
      << ",\"output_records\":" << s.records << ",\"reset_edges\":" << s.reset_edges
      << ",\"register_reads\":{";
    for (std::size_t i = 0; i < entries; ++i) {
        if (i) o << ',';
        json_string(o, map.entry_name(regs::reg_id(i)));
        o << ':' << s.register_reads[i];
    }
    o << "},\"register_writes\":{";
    for (std::size_t i = 0; i < entries; ++i) {
        if (i) o << ',';
        json_string(o, map.entry_name(regs::reg_id(i)));
        o << ':' << s.register_writes[i];
    }
    o << '}';
    write_ip_stats(o);
    o << "}}";
}

// ---- lt_view_base ---------------------------------------------------------------------------

lt_view_base::lt_view_base(sc_module_name name, const char* ip, const config_identity& identity,
                           clocked_core& core, const control_frame& frame, fault_sink& faults,
                           const sc_time& period)
    : view_base(name, ip, "lt", identity, core, frame, faults, period.value()), period_(period) {
    if (period_ == SC_ZERO_TIME) throw std::invalid_argument("clock period must be positive");
    SC_METHOD(on_wake);
    sensitive << wake_;
    dont_initialize();
}

std::uint64_t lt_view_base::access_cycle(const sc_time& delay) const {
    return cycle_of(sc_time_stamp() + delay);
}

bool lt_view_base::record_delay(const output_record& r, sc_time& delay) {
    const sc_time at = edge_time(r.edge), now = sc_time_stamp();
    if (at < now) return false;
    delay = at - now;
    return true;
}

std::string lt_view_base::time_label(const sc_time& delay) const {
    std::string t = (sc_time_stamp() + delay).to_string(); // "10 ns" -> "10ns": one field
    t.erase(std::remove(t.begin(), t.end(), ' '), t.end());
    return t;
}

void lt_view_base::record_device_input(std::uint32_t port, const sc_time& delay,
                                       std::uint32_t value) {
    engine_.record_input(port, (sc_time_stamp() + delay).value(), value);
    rearm();
}

void lt_view_base::settle(const sc_time& t) {
    engine_.advance_to(cycle_of(t));
    after_settle();
    rearm();
}

void lt_view_base::start_of_simulation() {
    engine_.power_on();
    rearm();
}

void lt_view_base::on_wake() { settle(sc_time_stamp()); }

void lt_view_base::rearm() {
    // One pending notification per view, re-armed to the earliest deadline. The deadlines live in
    // the engine, so sc_event coalescing cannot lose one.
    wake_.cancel();
    const auto d = engine_.next_deadline();
    if (!d) return;
    const sc_time at = edge_time(*d), now = sc_time_stamp();
    if (at < now) {
        model_fault("negative-delay", "deadline edge " + std::to_string(*d) + " is in the past");
        return;
    }
    wake_.notify(at - now);
}

// ---- ut_view_base ---------------------------------------------------------------------------

ut_view_base::ut_view_base(sc_module_name name, const char* ip, const config_identity& identity,
                           clocked_core& core, fault_sink& faults)
    : view_base(name, ip, "ut", identity, core, ut_frame, faults, 1) {}

void ut_view_base::end_of_elaboration() {
    view_base::end_of_elaboration();
    engine_.power_on();
}

void ut_view_base::advance_steps(std::uint64_t n) {
    step_ += n;
    ut_frame.publish_through(step_);
    engine_.advance_to(step_);
    // Each retirement adds two control changes, and a lookup walks all that are kept: without
    // this, a run of n instructions costs n * n. The engine never reads a cycle older than
    // applied - 1. With every edge up to `applied` taken, its next edge reads cycle `applied`.
    // An access or a pending operation belongs to cycle `applied` or a later one, and is judged
    // by that cycle and the one before it.
    const auto applied = engine_.applied();
    if (applied > 0) ut_frame.forget_before(applied - 1);
}

void ut_view_base::after_access() { advance_steps(1); }

void ut_view_base::reset() {
    ut_frame.set_from(step_ + 1, ctrl_state{false, held_, false});
    advance_steps(1); // first cycle with reset asserted
    ut_frame.set_from(step_ + 1, ctrl_state{true, held_, false});
    advance_steps(1); // the reset edge; this cycle runs
}

void ut_view_base::set_boot_hold(bool held) {
    if (held == held_) return;
    held_ = held;
    ut_frame.set_from(step_ + 1, ctrl_state{true, held, false});
    advance_steps(held ? 2 : 1);
}

void ut_view_base::advance_retiring(std::uint64_t n) {
    if (n == 0) return;
    if (!engine_.ready() || held_) {
        model_fault("retirement-outside-run",
                    std::to_string(n) + " retirement(s) reported before the first reset or while "
                                        "boot_hold is applied");
        return;
    }
    // Cycles step+1 .. step+n carry the retirement; edges step+2 .. step+n+1 count it.
    ut_frame.set_from(step_ + 1, ctrl_state{true, false, true});
    ut_frame.set_from(step_ + 1 + n, ctrl_state{true, false, false});
    advance_steps(n + 1);
}

void ut_view_base::record_device_input(std::uint32_t port, std::uint32_t value,
                                       unsigned settle_edges) {
    engine_.record_input(port, step_, value);
    advance_steps(settle_edges);
}

std::string ut_view_base::time_label(const sc_time&) const { return "#" + std::to_string(step_); }

} // namespace kalam::ip
