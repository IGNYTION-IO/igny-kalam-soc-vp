// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : spis_views.cpp
// Created     : 2026-12-01
// Description : SPI slave timing views (UT, LT) and the boot port.
// =============================================================================
// SPI slave timing views. Timing, ports and parameters only: no register decode, values or
// effects here.
#include <kalam/ip/spis/spis_views.hpp>

#include <ostream>

namespace kalam::ip::spis {

using namespace sc_core;

namespace {
// The two points SPIS-09 does not name. Both rungs declare them from construction.
const char* const provisional_id = "PROVISIONAL-SPI-SLAVE-CAPTURE-AND-PIN-ORDER";
const char* const provisional_text =
    "SPIS-09 does not name two points, and the slave follows the reference RTL (kit v1.3.0) in both "
    "until they are clarified: a word the host reads is captured on the edge that receives the byte "
    "before its first byte, a core store on that edge included; and when changes of spis_cs_n and "
    "spis_sclk are acted on at one edge, the spis_cs_n change is taken and the spis_sclk change "
    "has no effect";
// SPIS-09 read against the section 8 register table. Both rungs declare it from construction.
const char* const host_wrote_id = "PROVISIONAL-SPI-SLAVE-HOST-WROTE-MAILBOX-ONLY";
const char* const host_wrote_text =
    "SPIS-09 can be read as setting STATUS.HOST_WROTE for an instruction memory word too; until that "
    "is clarified only a mailbox word sets it, as the section 8 register table says and the "
    "reference RTL (kit v1.3.0) does, and a WRITE_IMEM word leaves it as it is";

// SPIS-01, BOOT-05: the slave's timing holds for spis_sclk up to clk / 8.
constexpr std::uint32_t min_half = 4;

const char* const level_id = "SPI-SLAVE-CLOCK-LEVEL-LATE";
const char* const level_text =
    "the host's spis_sclk idle level (its CPOL) reaches the slave only with the host's first "
    "byte; it was placed after the slave had run past the select, or the host changed CPOL while "
    "selected, so the slave saw that spis_sclk change as a clock edge where the host made it "
    "earlier (SPIS-01)";
} // namespace

params::params()
    : mailbox_words("mailbox_words", kalam::ip::spis::mailbox_words),
      host_write_wins("host_write_wins", true), synchronizer_stages("synchronizer_stages", 2) {
    describe_param(mailbox_words,
                   {"structural", "SPEC:8", "ut,lt", "mirrored",
                    "Number of mailbox registers MBOX0 to MBOXn; changes the register map, the "
                    "WRITE_MBOX and READ_MBOX wrap and kalam.h",
                    "16 (another count needs a reviewed variant contract)"});
    describe_param(host_write_wins,
                   {"behavioral", "SPIS-03", "ut,lt", "mirrored",
                    "Which write a mailbox register keeps when the host and the core write it on "
                    "the same edge",
                    "true (false needs a reviewed variant contract)"});
    describe_param(synchronizer_stages,
                   {"behavioral", "TOP-03", "ut,lt", "mirrored",
                    "Flops each SPI pin passes before the slave uses it, so when the slave acts",
                    "2 (another value needs a reviewed variant contract)"});
}

bool params::validate(std::vector<std::string>& why) const {
    const std::size_t before = why.size();
    auto refuse = [&why](const std::string& name, const std::string& value, const char* klass,
                         const std::string& allowed, const std::string& reason) {
        why.push_back(name + " = " + value + " refused (class " + klass + ", allowed " + allowed +
                      "): " + reason);
    };
    if (mailbox_words.get_value() != kalam::ip::spis::mailbox_words)
        refuse(mailbox_words.name(), std::to_string(mailbox_words.get_value()), "structural",
               std::to_string(kalam::ip::spis::mailbox_words),
               "the register bank was generated for 16 mailbox registers, and no other count "
               "has a reviewed variant contract");
    if (!host_write_wins.get_value())
        refuse(host_write_wins.name(), "false", "behavioral", "true",
               "SPIS-03 requires the host's write to win, and no variant without it has a "
               "reviewed contract");
    if (synchronizer_stages.get_value() != 2)
        refuse(synchronizer_stages.name(), std::to_string(synchronizer_stages.get_value()),
               "behavioral", "2",
               "TOP-03 requires a 2-flop synchroniser, and no other depth has a reviewed "
               "variant contract");
    return why.size() == before;
}

// ---- the boot port --------------------------------------------------------------------------

std::uint32_t boot_side::imem_word(std::uint8_t index, std::uint64_t edge) const {
    // The memory changes only through this port while boot_hold is applied (MEM-02), so the word
    // it holds now is the word it holds on the slave's edge.
    if (!boot.size()) {
        ++refusals_;
        boot_fault("boot-port-unbound",
                   "READ_IMEM under boot_hold has no instruction memory to read (section 6, "
                   "MEM-02); the platform binds the boot port. The word is sent as 0",
                   edge);
        return 0;
    }
    std::uint32_t word = 0;
    if (!boot->read_word(index, word)) {
        ++refusals_;
        boot_fault("boot-port-refused",
                   "the instruction memory refused READ_IMEM's read of word " +
                       std::to_string(index) + "; the word is sent as 0",
                   edge);
        return 0;
    }
    return word;
}

std::uint32_t boot_side::peek_word(std::uint8_t index) const {
    std::uint32_t word = 0;
    if (!boot.size() || !boot->read_word(index, word)) return 0;
    return word;
}

void boot_side::deliver_boot(const output_record& r, const sc_time& delay) {
    if (r.port == out_port_imem_index) {
        index_ = r.value;
        have_index_ = true;
        return;
    }
    if (r.port != out_port_imem_word || !have_index_) {
        boot_fault("unexpected-record", "the SPI slave drives no port " + std::to_string(r.port),
                   r.edge);
        return;
    }
    have_index_ = false;
    if (!boot.size()) {
        ++refusals_;
        boot_fault("boot-port-unbound",
                   "a WRITE_IMEM word under boot_hold has no instruction memory to go to "
                   "(MEM-02); the platform binds the boot port. The word is lost",
                   r.edge);
        return;
    }
    if (boot->write_word(std::uint8_t(index_), r.value, delay)) {
        ++writes_;
        return;
    }
    ++refusals_;
    boot_fault("boot-port-refused",
               "the instruction memory refused WRITE_IMEM's word " + std::to_string(index_) +
                   " (MEM-02, R6)",
               r.edge);
}

// ---- the bus side ---------------------------------------------------------------------------

void bus_device::chip_select(bool selected, const sc_time& delay) { select(selected, delay); }

std::uint8_t bus_device::transfer(const spim::spi_frame& f, const sc_time& delay) {
    ++transfers_;
    std::uint64_t first = 0;
    if (!begin(f, delay, first)) {
        ++refused_;
        return 0;
    }
    const schedule s = master_schedule(f.mosi, f.cpol, f.cpha, f.half, first, drive_);
    // The answer: what the slave drives when the host samples, from the state at `first` and the
    // controls known now.
    const std::uint64_t from = applied();
    const core::prediction p = core_.predict(from, drive_, s.drives, s.samples, controls());
    answered(p, from, s.samples);
    drive_lines(s);
    if (!s.drives.empty()) drive_ = s.drives.back().level;
    std::uint8_t miso = 0; // wire order: the first bit sampled is bit 7
    for (std::size_t b = 0; b < 8 && b < p.miso.size(); ++b)
        if (p.miso[b]) miso = std::uint8_t(miso | (0x80u >> b));
    return miso;
}

void bus_device::mailbox_index_undefined(std::uint8_t cmd, std::uint8_t index,
                                         std::uint64_t edge) {
    const bool write = cmd == command::write_mbox;
    host_fault("mailbox-index-undefined",
               std::string(write ? "WRITE_MBOX" : "READ_MBOX") + " names mailbox register " +
                   std::to_string(index) +
                   "; the Spec gives registers 0 to 15 (sections 6 and 8). The slave ignores the "
                   "transaction: it " +
                   (write ? "writes nothing" : "sends 0, which is no register's value"),
               edge);
}

void bus_device::transaction_overlong(std::uint8_t cmd, std::uint64_t edge) {
    host_fault("spi-transaction-overlong",
               "a transaction (command byte " + std::to_string(cmd) + ") is longer than " +
                   std::to_string(max_transaction) +
                   " bytes, and the Spec does not say what the slave then does (section 6). From "
                   "this byte on it writes nothing and sends 0; words completed before stay "
                   "written",
               edge);
}

namespace {
void write_core_stats(std::ostream& o, const counts& c, std::uint64_t transfers,
                      std::uint64_t refused, std::uint64_t boot_writes,
                      std::uint64_t boot_refusals) {
    o << ",\"bus_transfers\":" << transfers << ",\"refused_transfers\":" << refused
      << ",\"selections\":" << c.selections << ",\"deselections\":" << c.deselections
      << ",\"bytes_received\":" << c.bytes_received << ",\"write_imem\":" << c.write_imem
      << ",\"read_imem\":" << c.read_imem << ",\"write_mbox\":" << c.write_mbox
      << ",\"read_mbox\":" << c.read_mbox << ",\"read_id\":" << c.read_id
      << ",\"unknown_commands\":" << c.unknown_commands
      << ",\"undefined_indexes\":" << c.undefined_indexes
      << ",\"overlong_transactions\":" << c.overlong_transactions
      << ",\"imem_words_written\":" << c.imem_words_written
      << ",\"imem_words_ignored\":" << c.imem_words_ignored
      << ",\"imem_words_read\":" << c.imem_words_read
      << ",\"mbox_words_written\":" << c.mbox_words_written
      << ",\"mbox_words_read\":" << c.mbox_words_read
      << ",\"discarded_words\":" << c.discarded_words << ",\"mode_forced\":" << c.mode_forced
      << ",\"host_write_wins\":" << c.host_write_wins
      << ",\"host_wrote_set_wins\":" << c.host_wrote_set_wins
      << ",\"boot_port_writes\":" << boot_writes << ",\"boot_port_refusals\":" << boot_refusals;
}

void record_idle(engine& e) {
    // A deselected host: spis_cs_n high, spis_sclk and spis_mosi low (the datasheet).
    e.record_input(in_port_sclk, 0, 0);
    e.record_input(in_port_mosi, 0, 0);
    e.record_input(in_port_cs_n, 0, 1);
}
} // namespace

// ---- LT -------------------------------------------------------------------------------------

lt::lt(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       const control_frame& frame, fault_sink& faults, const sc_time& period)
    : core_holder(desc),
      lt_view_base(name, "spi_slave", identity, spis_core, frame, faults, period),
      bus_device(spis_core), frame_(frame) {
    spi.bind(*this);
    spis_core.connect_imem(*this);
    spis_core.connect_monitor(*this);
    own_param(spis_params.mailbox_words);
    own_param(spis_params.host_write_wins);
    own_param(spis_params.synchronizer_stages);
    record_idle(engine_);
    deviation(provisional_id, provisional_text);
    deviation(host_wrote_id, host_wrote_text);
    SC_METHOD(on_catch_up);
    sensitive << catch_up_event_;
    dont_initialize();
}

void lt::validate_params(std::vector<std::string>& why) const { spis_params.validate(why); }

void lt::write_ip_stats(std::ostream& o) const {
    write_core_stats(o, spis_core.counted(), transfers(), refused_transfers(), boot_writes(),
                     boot_refusals());
    o << ",\"answer_mismatches\":" << mismatches_;
}

void lt::deliver_to_devices(const output_record& r, const sc_time& delay) {
    deliver_boot(r, delay);
}

void lt::boot_fault(const char* code, const std::string& detail, std::uint64_t edge) const {
    const_cast<lt*>(this)->engine_.report_fault(fault_kind::model_fault, code, detail, edge);
}

void lt::host_fault(const char* code, const std::string& detail, std::uint64_t edge) {
    engine_.report_fault(fault_kind::initiator_contract, code, detail, edge);
}

void lt::after_access() {
    lt_view_base::after_access();
    check_answers();
}

// The platform's settle, at quantum synchronisation, pause, EXIT and end of simulation, applies
// edges with no access after them: a sample among them is checked here.
void lt::after_settle() { check_answers(); }

void lt::select(bool selected, const sc_time& delay) {
    const sc_time at = sc_time_stamp() + delay;
    if (edge_time(cycle_of(at)) != at) {
        model_fault("bus-timing", "a chip-select change at " + at.to_string() +
                                      " is not on a clock edge (SPIS-01: one clock)");
        return;
    }
    // Recorded on its edge, and seen by the synchroniser on the next one.
    record_device_input(in_port_cs_n, delay, selected ? 0u : 1u);
    drive_.cs_n = !selected;
    if (selected && !selected_) {
        level_known_ = false;
        select_at_ = at;
    }
    selected_ = selected;
}

bool lt::begin(const spim::spi_frame& f, const sc_time& delay, std::uint64_t& first) {
    const sc_time at = sc_time_stamp() + delay;
    if (f.clock != period() || f.half == 0) {
        model_fault("bus-timing", "a byte's clock (period " + f.clock.to_string() + ", half " +
                                      std::to_string(f.half) +
                                      " clocks) does not fit this slave's clock " +
                                      period().to_string() + " (SPIS-01: one clock)");
        return false;
    }
    first = cycle_of(at);
    if (edge_time(first) != at) {
        model_fault("bus-timing", "a byte starts at " + at.to_string() +
                                      ", which is not a clock edge");
        return false;
    }
    if (f.half < min_half) {
        engine_.report_fault(fault_kind::initiator_contract, "spi-clock-too-fast",
                             "a byte's spis_sclk half period is " + std::to_string(f.half) +
                                 " clocks; the slave works for spis_sclk up to clk / 8, a half "
                                 "period of 4 clocks or more (SPIS-01, BOOT-05)",
                             first);
        return false;
    }
    if (drive_.sclk != f.cpol) {
        // spis_sclk idles at the host's CPOL. With the select not yet seen by the slave, the level
        // belongs at the select: there a same-edge spis_sclk change is no clock edge, since the
        // CS fall takes its place.
        const bool at_select = selected_ && !level_known_;
        if (!at_select || eng().applied() > cycle_of(select_at_)) deviation(level_id, level_text);
        const sc_time when = at_select && eng().applied() <= cycle_of(select_at_) ? select_at_ : at;
        engine_.record_input(in_port_sclk, when.value(), f.cpol ? 1u : 0u);
        drive_.sclk = f.cpol;
    }
    if (selected_) level_known_ = true;
    // Apply every edge up to the byte's first: the core then holds the state the host's drive
    // starts from, with every core access made before it. The settle checks the last byte.
    settle(at);
    return true;
}

void lt::drive_lines(const schedule& s) {
    // Each change is made on its edge and seen by the synchroniser on the next one.
    for (const auto& d : s.drives) {
        const sc_time delay = edge_time(d.edge) - sc_time_stamp();
        record_device_input(in_port_sclk, delay, d.level.sclk ? 1u : 0u);
        record_device_input(in_port_mosi, delay, d.level.mosi ? 1u : 0u);
    }
}

void lt::answered(const core::prediction& p, std::uint64_t from,
                  const std::vector<std::uint64_t>& samples) {
    deviation("LT-SPI-SLAVE-ANSWER-AT-START",
              "a byte is one call, answered when it starts, with the reset and boot_hold published "
              "by then. If a later reset, boot_hold change, deselect or core write changes what "
              "the slave drives at one of the host's samples, the host already has the wrong byte: "
              "the view reports it as a model fault, answer-mismatch (SPIS-01, RST-01)");
    // What the host was told, to compare with what the slave then does.
    answer a;
    for (std::size_t i = 0; i < samples.size(); ++i) a.push_back({samples[i], p.miso[i]});
    answers_.push_back(a);
    // A mailbox byte set after the byte's first edge and sent in it: the answer used the mailbox
    // as it was then, so a core write before the load can change it.
    for (const auto& l : p.loads) {
        if (l.edge <= from || l.edge > samples.back() || !l.mailbox) continue;
        deviation("LT-SPI-SLAVE-LATE-SNAP",
                  "a byte started before the slave set the mailbox byte it sends; the answer "
                  "assumes no core write to that mailbox register in between (SPIS-03)");
    }
    // A WRITE_IMEM word reaches the boot port on its own edge: wake there (MEM-02).
    for (const auto w : p.words) catch_up_.insert(w);
    arm_catch_up();
}

void lt::check_answers() {
    const std::uint64_t done = eng().applied();
    std::vector<answer> open;
    for (const auto& a : answers_) {
        bool wrong = false;
        std::size_t i = 0;
        for (; i < a.size() && a[i].cycle <= done && !wrong; ++i) {
            if (spis_core.miso_in(a[i].cycle) == a[i].level) continue;
            wrong = true; // one report for the byte
            ++mismatches_;
            engine_.report_fault(
                fault_kind::model_fault, "answer-mismatch",
                std::string("the host was answered MISO = ") + (a[i].level ? "1" : "0") +
                    " for its sample in this cycle, and the slave did not drive that level: a "
                    "reset, boot_hold change, deselect or core write changed the byte after it "
                    "started (LT-SPI-SLAVE-ANSWER-AT-START)",
                a[i].cycle);
        }
        if (!wrong && i < a.size())
            open.emplace_back(a.begin() + static_cast<std::ptrdiff_t>(i), a.end());
    }
    answers_ = open;
}

void lt::arm_catch_up() {
    catch_up_event_.cancel();
    if (catch_up_.empty()) return;
    const sc_time at = edge_time(*catch_up_.begin()), now = sc_time_stamp();
    catch_up_event_.notify(at > now ? at - now : SC_ZERO_TIME);
}

void lt::on_catch_up() {
    const std::uint64_t c = cycle_of(sc_time_stamp());
    while (!catch_up_.empty() && *catch_up_.begin() <= c) catch_up_.erase(catch_up_.begin());
    settle(sc_time_stamp()); // checks the answers
    arm_catch_up();
}

// ---- UT -------------------------------------------------------------------------------------

ut::ut(sc_module_name name, const regs::bank_desc& desc, const config_identity& identity,
       fault_sink& faults)
    : core_holder(desc), ut_view_base(name, "spi_slave", identity, spis_core, faults),
      bus_device(spis_core) {
    spi.bind(*this);
    spis_core.connect_imem(*this);
    spis_core.connect_monitor(*this);
    own_param(spis_params.mailbox_words);
    own_param(spis_params.host_write_wins);
    own_param(spis_params.synchronizer_stages);
    record_idle(engine_);
    deviation(provisional_id, provisional_text);
    deviation(host_wrote_id, host_wrote_text);
}

void ut::validate_params(std::vector<std::string>& why) const { spis_params.validate(why); }

void ut::write_ip_stats(std::ostream& o) const {
    write_core_stats(o, spis_core.counted(), transfers(), refused_transfers(), boot_writes(),
                     boot_refusals());
}

void ut::deliver_to_devices(const output_record& r, const sc_time& delay) {
    deliver_boot(r, delay);
}

void ut::boot_fault(const char* code, const std::string& detail, std::uint64_t edge) const {
    const_cast<ut*>(this)->engine_.report_fault(fault_kind::model_fault, code, detail, edge);
}

void ut::host_fault(const char* code, const std::string& detail, std::uint64_t edge) {
    engine_.report_fault(fault_kind::initiator_contract, code, detail, edge);
}

void ut::place_select(bool sclk) {
    // The CS fall and the idle level on one step: the CS fall takes the place of a same-edge
    // spis_sclk change. Three steps carry the select through the synchroniser.
    record_device_input(in_port_sclk, sclk ? 1u : 0u, 0);
    record_device_input(in_port_cs_n, 0, 3);
    drive_.sclk = sclk;
    drive_.cs_n = false;
    pending_select_ = false;
}

void ut::select(bool selected, const sc_time&) {
    if (selected) {
        if (!drive_.cs_n || pending_select_) return;
        pending_select_ = true;
        deviation("UT-SPI-SLAVE-SELECT-AT-FIRST-BYTE",
                  "UT has no clock and the host's spis_sclk idle level arrives with its first "
                  "byte: a select takes effect at that byte or at the deselect, so STATUS.SELECTED "
                  "reads 0 until then (SPIS-02)");
        return;
    }
    if (pending_select_) place_select(drive_.sclk);
    if (drive_.cs_n) return;
    record_device_input(in_port_cs_n, 1, 3);
    drive_.cs_n = true;
}

bool ut::begin(const spim::spi_frame& f, const sc_time&, std::uint64_t& first) {
    if (f.half < min_half) {
        engine_.report_fault(fault_kind::initiator_contract, "spi-clock-too-fast",
                             "a byte's spis_sclk half period is " + std::to_string(f.half) +
                                 " clocks; the slave works for spis_sclk up to clk / 8, a half "
                                 "period of 4 clocks or more (SPIS-01, BOOT-05)",
                             step());
        return false;
    }
    if (pending_select_) {
        place_select(f.cpol);
    } else if (drive_.sclk != f.cpol) {
        if (!drive_.cs_n) deviation(level_id, level_text);
        record_device_input(in_port_sclk, f.cpol ? 1u : 0u, 0);
        drive_.sclk = f.cpol;
    }
    first = step();
    deviation("UT-SPI-SLAVE-IN-CALL",
              "UT has no clock: each byte runs within the host's call, over the host's clocks as "
              "this view's steps, so the registers, STATUS and the instruction memory hold its "
              "result when the call returns (SPIS-01)");
    return true;
}

void ut::drive_lines(const schedule& s) {
    // Each change is recorded at its step and seen on the next. The steps up to a change re-record
    // the SCLK level already in force, which changes nothing.
    bool sclk = drive_.sclk;
    for (const auto& d : s.drives) {
        if (d.edge > step())
            record_device_input(in_port_sclk, sclk ? 1u : 0u, unsigned(d.edge - step()));
        record_device_input(in_port_sclk, d.level.sclk ? 1u : 0u, 0);
        record_device_input(in_port_mosi, d.level.mosi ? 1u : 0u, 0);
        sclk = d.level.sclk;
    }
    // Three more steps carry the last change through the synchroniser.
    if (s.end + 3 > step())
        record_device_input(in_port_sclk, sclk ? 1u : 0u, unsigned(s.end + 3 - step()));
}

} // namespace kalam::ip::spis
