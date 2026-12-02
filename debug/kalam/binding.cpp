// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : binding.cpp
// Created     : 2026-12-01
// Description : Translate remote debug operations to the settled CPU gate.
// =============================================================================
#include <kalam/debug/binding.hpp>
#include <kalam/platform/decoded_platform.hpp>
#include <algorithm>
#include <set>

namespace kalam::debug {
namespace r = riscv::debug;
namespace c = cpu::debug;
namespace {
constexpr r::hart_id hart = 1;
constexpr std::uint64_t dmem_base = 0x10000000;
constexpr auto rv32_limit = std::uint64_t{1} << 32;

c::token to_cpu(r::token t) { return {t.epoch, t.sequence, t.revision}; }
r::token to_wire(c::token t) { return {t.epoch, t.sequence, t.revision}; }

r::error translate(const c::error& error) {
    using C = c::error_kind;
    using R = r::error_kind;
    switch (error.kind()) {
    case C::not_ready: return {R::not_ready, error.what()};
    case C::busy: return {R::busy, error.what()};
    case C::range: return {R::range, error.what()};
    case C::stale: return {R::stale, error.what()};
    case C::terminal: return {R::terminal, error.what()};
    case C::capacity: return {R::capacity, error.what()};
    case C::capability: return {R::capability, error.what()};
    }
    throw std::logic_error("unknown CPU debug refusal");
}

void authorize(const c::snapshot& stop, r::token token, r::hart_id id) {
    if (id != hart) throw c::error(c::error_kind::range, "unknown hart");
    if (stop.state != to_cpu(token)) throw c::error(c::error_kind::stale, "stale stop token");
}

void drain() {
    const auto time = sc_core::sc_time_stamp();
    for (unsigned delta = 0; sc_core::sc_pending_activity_at_current_time(); ++delta) {
        if (delta == 64) throw std::runtime_error("debug gate did not quiesce");
        sc_core::sc_start(sc_core::SC_ZERO_TIME);
        if (time != sc_core::sc_time_stamp()) throw std::logic_error("debug drain advanced model time");
    }
}

r::stop_record translate(const c::snapshot& snapshot, const cpu::run_result& result) {
    using C = c::stop_reason;
    using R = r::stop_kind;
    r::stop_record stop{to_wire(snapshot.state), hart, R::failure, 5, snapshot.terminal,
                        snapshot.address, snapshot.exit_code, {}};
    switch (snapshot.reason) {
    case C::attach: stop.reason = R::attach; break;
    case C::interrupt: stop.reason = R::interrupt; stop.signal = 2; break;
    case C::execute: stop.reason = R::hardware_break; break;
    case C::access_watch: stop.reason = R::access_watch; break;
    case C::write_watch: stop.reason = R::write_watch; break;
    case C::read_watch: stop.reason = R::read_watch; break;
    case C::step: stop.reason = R::step; break;
    case C::target_halt:
        stop.reason = R::target_halt;
        switch (snapshot.cause) {
        case cpu::halt_reason::illegal: stop.signal = 4; stop.target_code = "illegal"; break;
        case cpu::halt_reason::ecall: stop.target_code = "ecall"; break;
        case cpu::halt_reason::ebreak: stop.target_code = "ebreak"; break;
        case cpu::halt_reason::misaligned_load: stop.signal = 10; stop.target_code = "misaligned_load"; break;
        case cpu::halt_reason::misaligned_store: stop.signal = 10; stop.target_code = "misaligned_store"; break;
        case cpu::halt_reason::misaligned_target: stop.signal = 10; stop.target_code = "misaligned_target"; break;
        case cpu::halt_reason::none: break;
        }
        break;
    case C::budget: stop.reason = R::budget; stop.signal = 6; stop.target_code = "budget"; break;
    case C::exit: stop.reason = R::exit; stop.signal = 0; break;
    case C::failure: stop.signal = 6; stop.target_code = result.error; break;
    }
    return stop;
}

bool contains(const r::region& region, std::uint64_t address, std::uint64_t length) {
    if (address < region.address) return false;
    const auto offset = address - region.address;
    return offset < region.length && length <= region.length - offset;
}

bool registers_readable(const regs::bank_desc& bank, std::uint64_t address, std::size_t length) {
    if (address % 4 || length % 4) return false;
    for (std::uint64_t offset = address - bank.base; length; offset += 4, length -= 4) {
        const auto end = bank.registers + bank.count;
        auto reg = std::find_if(bank.registers, end, [offset](const auto& item) { return item.offset == offset; });
        if (reg == end || reg->mode == regs::access::wo) return false;
    }
    return true;
}
}

binding::binding(platform::decoded_platform& soc, bool attach) : soc_(soc) {
    r::hart_desc core{hart, 32, 32, r::base_isa::i, {}, {}};
    const std::string feature = "org.gnu.gdb.riscv.cpu";
    for (unsigned i = 0; i < 32; ++i)
        core.registers.push_back({i, i, 32, r::reg_kind::gpr, "x" + std::to_string(i), feature, i != 0});
    core.registers.push_back({32, 0, 32, r::reg_kind::pc, "pc", feature, true});
    description_.harts.push_back(std::move(core));
    description_.operations = {true, false, true, true, true, c::max_points};
    description_.memory = {
        {0, soc.imem_bytes.get_value(), r::region_kind::rom, true, false, false},
        {dmem_base, soc.dmem_bytes.get_value(), r::region_kind::ram, true, false, false}
    };
    const auto& unavailable = soc.unavailable_peripherals();
    for (const auto* bank : regs::generated::peripheral_banks) {
        const bool readable = std::find(unavailable.begin(), unavailable.end(), bank) == unavailable.end();
        description_.memory.push_back(
            {bank->base, bank->window_bytes, r::region_kind::ram, readable, false, false});
    }
    description_.readonly_monitor_prefixes = {"state", "cycle", "rung", "cci list", "cci get"};
    value_watches_.reserve(c::max_points);
    soc.cpu0.enable_debug_gate([&soc](std::uint32_t pc) -> std::optional<std::uint32_t> {
        const auto& memory = soc.imem_core();
        if (!memory.ready()) return std::nullopt;
        return memory.word((pc % memory.size_bytes()) / 4);
    }, attach, [&soc] { return soc.domain.exit_code(); });
}

r::stop_record binding::validate_watch_stop(r::stop_record stop) {
    if (stop.reason != r::stop_kind::write_watch || !stop.address) return stop;
    for (const auto& watch : value_watches_) {
        if (*stop.address < watch.address || *stop.address - watch.address >= watch.length) continue;
        const auto value = read_memory(stop.state, hart, watch.address, watch.length);
        if (const auto* error = std::get_if<r::error>(&value)) {
            stop.reason = r::stop_kind::failure;
            stop.terminal = true;
            stop.signal = 6;
            stop.target_code = "debug-access: " + error->detail;
            access_failure_ = stop;
            break;
        }
    }
    return stop;
}

std::optional<r::stop_record> binding::advance() {
    // A parked debugger may poll repeatedly. Settlement happens only on a new
    // arrival, since an already published stop has completed that work.
    auto current = inspect();
    if (const auto* stopped = std::get_if<r::stop_record>(&current)) return *stopped;
    auto& cpu = soc_.cpu0;
    if (!cpu.at_gate()) sc_core::sc_start();
    const auto gate = cpu.at_gate();
    if (!gate) throw std::runtime_error("kernel returned without a CPU debug gate");
    drain();
    if (!gate->terminal) soc_.domain.settle(gate->cycle);
    drain();
    auto stop = cpu.prepare_gate();
    if (!stop) stop = cpu.release_gate();
    if (stop) return validate_watch_stop(translate(*stop, cpu.result()));
    sc_core::sc_start();
    return std::nullopt;
}

const r::description& binding::describe() const { return description_; }

r::result<r::stop_record> binding::inspect() const {
    if (access_failure_) return *access_failure_;
    try { return translate(soc_.cpu0.inspect(), soc_.cpu0.result()); }
    catch (const c::error& error) { return translate(error); }
}

r::result<std::vector<r::reg_value>> binding::read_registers(
    r::token token, r::hart_id id, const std::vector<std::uint32_t>& numbers) const {
    try {
        const auto stop = soc_.cpu0.inspect();
        authorize(stop, token, id);
        if (!stop.registers) return r::error{r::error_kind::not_ready, "registers not initialized"};
        std::vector<r::reg_value> values;
        values.reserve(numbers.size());
        for (const auto n : numbers) {
            if (n > 32) return r::error{r::error_kind::range, "unknown register"};
            auto value = n == 32 ? stop.registers->pc : stop.registers->x[n];
            r::bytes bytes(4);
            for (auto& byte : bytes) {
                byte = static_cast<std::uint8_t>(value);
                value >>= 8;
            }
            values.push_back({n, std::move(bytes)});
        }
        return values;
    } catch (const c::error& error) { return translate(error); }
}

r::result<r::token> binding::write_registers(
    r::token token, r::hart_id id, const std::vector<r::reg_value>& values) {
    if (access_failure_) return r::error{r::error_kind::terminal, "debug access failed"};
    try {
        const auto stop = soc_.cpu0.inspect();
        authorize(stop, token, id);
        if (stop.terminal) return r::error{r::error_kind::terminal, "target is terminal"};
        if (!stop.registers) return r::error{r::error_kind::not_ready, "registers not initialized"};
        auto updated = *stop.registers;
        std::set<std::uint32_t> seen;
        for (const auto& reg : values) {
            if (reg.number > 32 || reg.value.size() != 4 || !seen.insert(reg.number).second)
                return r::error{r::error_kind::range, "invalid register value or duplicate number"};
            std::uint32_t word = 0;
            for (unsigned i = 0; i < 4; ++i) word |= std::uint32_t(reg.value[i]) << (8 * i);
            if (reg.number == 32) updated.pc = word;
            else updated.x[reg.number] = word;
        }
        if (updated.x[0]) return r::error{r::error_kind::capability, "x0 is immutable"};
        const auto controls = soc_.domain.controls(stop.cycles);
        if (stop.halted || !controls.reset_n || controls.boot_hold)
            return r::error{r::error_kind::capability, "registers are unavailable for edit in this phase"};
        if (updated.x == stop.registers->x && updated.pc == stop.registers->pc) return token;
        return to_wire(soc_.cpu0.write_registers(stop.state, updated).state);
    } catch (const c::error& error) { return translate(error); }
}

r::result<r::bytes> binding::read_memory(
    r::token token, r::hart_id id, std::uint64_t address, std::size_t length) const {
    try {
        const auto stop = soc_.cpu0.inspect();
        authorize(stop, token, id);
        if (!stop.registers) return r::error{r::error_kind::not_ready, "target not initialized"};
    } catch (const c::error& error) { return translate(error); }
    if (!length) return r::bytes{};
    const r::error unreadable{r::error_kind::access, "value is not debug-readable; use awatch"};
    const auto region = std::find_if(description_.memory.begin(), description_.memory.end(),
        [address, length](const auto& item) { return contains(item, address, length); });
    if (region == description_.memory.end() || !region->readable) return unreadable;
    for (const auto* bank : regs::generated::peripheral_banks) {
        if (bank->base == region->address && !registers_readable(*bank, address, length)) return unreadable;
    }
    r::bytes value(length);
    for (std::size_t offset = 0; offset < length;) {
        const auto location = address + offset;
        const auto remaining = length - offset;
        const unsigned width = location % 4 == 0 && remaining >= 4 ? 4 :
                               location % 2 == 0 && remaining >= 2 ? 2 : 1;
        tlm::tlm_generic_payload request;
        request.set_read();
        request.set_address(location);
        request.set_data_ptr(value.data() + offset);
        request.set_data_length(width);
        request.set_streaming_width(width);
        const auto transferred = region->kind == r::region_kind::rom
            ? soc_.cpu0.fetch->transport_dbg(request) : soc_.cpu0.data->transport_dbg(request);
        if (transferred != width) return unreadable;
        offset += width;
    }
    return value;
}

r::result<r::token> binding::write_memory(r::token, r::hart_id, std::uint64_t, const r::bytes&) {
    return r::error{r::error_kind::capability, "stopped memory is read-only"};
}

r::result<r::token> binding::change_point(r::token token, r::hart_id id, r::point point, bool insert) {
    if (id != hart) return r::error{r::error_kind::range, "unknown hart"};
    if (access_failure_) return r::error{r::error_kind::terminal, "debug access failed"};
    c::point_kind kind;
    switch (point.kind) {
    case r::point_kind::hardware_execute: kind = c::point_kind::execute; break;
    case r::point_kind::write: kind = c::point_kind::write; break;
    case r::point_kind::read: kind = c::point_kind::read; break;
    case r::point_kind::access: kind = c::point_kind::access; break;
    default: return r::error{r::error_kind::capability, "software patching is unavailable"};
    }
    if (!point.length || point.address >= rv32_limit || point.length > rv32_limit - point.address)
        return r::error{r::error_kind::range, "invalid point range"};
    if (insert && kind == c::point_kind::write) {
        const auto probe = read_memory(token, id, point.address, point.length);
        if (const auto* error = std::get_if<r::error>(&probe))
            return error->kind == r::error_kind::access ? r::error{r::error_kind::capability, error->detail} : *error;
    }
    const c::point translated{kind, point.address, point.length};
    try {
        const auto updated = insert ? soc_.cpu0.insert_point(to_cpu(token), translated) :
                                      soc_.cpu0.remove_point(to_cpu(token), translated);
        if (kind == c::point_kind::write) {
            auto existing = std::find_if(value_watches_.begin(), value_watches_.end(), [&point](const auto& item) {
                return item.address == point.address && item.length == point.length;
            });
            if (insert && existing == value_watches_.end()) value_watches_.push_back(point);
            if (!insert && existing != value_watches_.end()) value_watches_.erase(existing);
        }
        return to_wire(updated);
    } catch (const c::error& error) { return translate(error); }
}

r::result<r::accepted> binding::resume(r::token token, const std::vector<r::run_action>& actions) {
    if (access_failure_) return r::error{r::error_kind::terminal, "debug access failed"};
    if (actions.size() != 1 || actions.front().hart != hart)
        return r::error{r::error_kind::range, "exactly one hart action is required"};
    const auto& action = actions.front();
    c::run_mode mode;
    switch (action.kind) {
    case r::run_kind::single_step: mode = c::run_mode::single_step; break;
    case r::run_kind::continue_run: mode = c::run_mode::continue_run; break;
    default: return r::error{r::error_kind::capability, "unsupported run action"};
    }
    try { soc_.cpu0.resume(to_cpu(token), mode, action.new_pc); }
    catch (const c::error& error) { return translate(error); }
    return r::accepted{};
}

void binding::request_halt_all() noexcept { soc_.cpu0.request_halt_all(); }

r::result<std::string> binding::monitor(r::token token, const std::vector<std::string>& query) const {
    try {
        const auto stop = soc_.cpu0.inspect();
        authorize(stop, token, hart);
        if (query == std::vector<std::string>{"state"}) {
            const auto record = std::get<r::stop_record>(inspect());
            if (record.terminal) return record.target_code.empty() ? std::string("terminal\n") : record.target_code + "\n";
            return std::string(stop.halted ? "halted\n" : "stopped\n");
        }
        if (query == std::vector<std::string>{"cycle"}) return std::to_string(stop.cycles) + "\n";
        if (query == std::vector<std::string>{"rung"}) return soc_.cpu0.abstraction.get_value() + "\n";
        const auto prefix = std::string(soc_.name()) + ".";
        auto broker = cci::cci_get_global_broker(cci::cci_originator("debug monitor"));
        if (query == std::vector<std::string>{"cci", "list"}) {
            std::vector<std::string> names;
            for (const auto& handle : broker.get_param_handles()) {
                std::string name = handle.name();
                if (name.rfind(prefix, 0) == 0) names.push_back(std::move(name));
            }
            std::sort(names.begin(), names.end());
            std::string output;
            for (const auto& name : names) output += name + "\n";
            return output;
        }
        if (query.size() == 3 && query[0] == "cci" && query[1] == "get" && query[2].rfind(prefix, 0) == 0) {
            auto handle = broker.get_param_handle(query[2]);
            if (handle.is_valid()) return handle.get_cci_value().to_json() + "\n";
            return r::error{r::error_kind::range, "unknown parameter"};
        }
        return r::error{r::error_kind::capability, "unknown read-only query"};
    } catch (const c::error& error) { return translate(error); }
}
}
