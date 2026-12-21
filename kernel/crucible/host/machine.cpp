// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "machine.hpp"

#include <sys/mman.h>

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include <fdt_writer/fdt_writer.hpp>

namespace kaos::crucible::host {

namespace {
thread_local HostMachine* t_current = nullptr;
// halt() unwinds to the delivery that called the upcall (LLD-01.8 §6). Frames built without
// exceptions are unwound without running their destructors, as a longjmp would; the core holds
// nothing a dead machine needs released.
struct Halted {};
constexpr std::size_t kGuard = 4096;

std::string fmt(const char* f, auto... a)
{
    char s[256];
    std::snprintf(s, sizeof s, f, a...);
    return s;
}
}  // namespace

HostMachine* current_machine() { return t_current; }

const char* run_result_name(RunResult r)
{
    switch (r) {
        case RunResult::done: return "done";
        case RunResult::quiescent: return "quiescent";
        case RunResult::step_limit: return "step_limit";
        case RunResult::panicked: return "panicked";
    }
    return "?";
}

// ---- The clock -------------------------------------------------------------------------------

std::uint64_t VirtualClock::ticks() const
{
    return true_ + std::uint64_t(std::int64_t(__int128(true_) * drift_ / 1'000'000));
}

void VirtualClock::advance_to_ticks(std::uint64_t t)
{
    while (ticks() < t) {   // invert the drift; at most a step or two
        const std::uint64_t gap = t - ticks();
        true_ += std::max<std::uint64_t>(1, std::uint64_t(__int128(gap) * 1'000'000 / (1'000'000 + drift_)));
    }
}

// ---- Building --------------------------------------------------------------------------------

HostMachine::HostMachine(Config c) : cfg_(std::move(c)), clock_(cfg_.timebase_hz), rec_(cfg_.record_capacity)
{
    if (cfg_.mode != Mode::sequential)
        throw std::runtime_error("Crucible-Host: only the sequential mode exists so far (build-order D-21, D-22)");
    if (cfg_.cores == 0 || cfg_.cores > 64) throw std::runtime_error("Crucible-Host: 1 to 64 cores");
    for (const Bank& b : cfg_.ram) {
        const std::size_t len = b.bytes + 2 * kGuard;
        void* p = mmap(nullptr, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED) throw std::runtime_error("Crucible-Host: mmap of RAM failed");
        auto* host = static_cast<std::byte*>(p) + kGuard;
        if (mprotect(host, b.bytes, PROT_READ | PROT_WRITE) != 0) throw std::runtime_error("Crucible-Host: mprotect failed");
        banks_.push_back({b.base, b.bytes, host, len});
    }
    cores_.resize(cfg_.cores);
    for (std::uint32_t i = 0; i < cfg_.cores; i++) {
        cores_[i].id = i;
        cores_[i].hartid = cfg_.hartid(i);
    }
    intc_.configure(cfg_.intc, cfg_.intc_sources, cfg_.cores);
    dma_.configure(cfg_.cbom_block, cfg_.seed, cfg_.evict_rate_ppm);
    rng_ = cfg_.seed * 0x9E3779B97F4A7C15 + 0x1234567;
    t_current = this;
}

HostMachine::~HostMachine()
{
    for (RamBank& b : banks_) munmap(b.host - kGuard, b.map_len);
    if (t_current == this) t_current = nullptr;
}

kaos::boot::ParseResult HostMachine::boot()
{
    if (cfg_.dtb_file.empty()) {
        dtb_ = kaos::test::write_fdt(cfg_);
    } else {
        std::ifstream in(cfg_.dtb_file, std::ios::binary);
        if (!in) throw std::runtime_error("Crucible-Host: cannot read " + cfg_.dtb_file);
        dtb_.assign(std::istreambuf_iterator<char>(in), {});
    }
    facts_ = std::make_unique<kaos::boot::BootFacts>();
    const std::uint64_t boot_hart = cfg_.dtb_file.empty() ? cfg_.hartid(0) : cfg_.dtb_boot_hart;
    const kaos::boot::ParseResult r = kaos::boot::parse(dtb_, boot_hart, *facts_);
    if (r.error == kaos::boot::Error::Ok) {
        cores_[0].started = true;
        intc_.core_started(0);
        clock_.set_drift_ppm(faults_.timer_drift_ppm);
    }
    return r;
}

MachineBuilder& MachineBuilder::feature(Feature f, bool on)
{
    if (on)
        c_.features |= 1u << unsigned(f);
    else
        c_.features &= ~(1u << unsigned(f));
    return *this;
}

MachineBuilder MachineBuilder::qemu_virt() { return MachineBuilder{}; }

MachineBuilder MachineBuilder::k1()
{
    MachineBuilder b;
    b.cores(8).ram(0, 256ull << 20).ram_bank(0x1'0000'0000, 256ull << 20).reserved(0, 0x80000)
        .timebase(24'000'000).intc(Intc::plic, 186).console_uart(0xd401'7000, 2);
    return b;
}

MachineBuilder MachineBuilder::k3()
{
    MachineBuilder b;
    b.cores(8).ram(0x1'0000'0000, 256ull << 20).timebase(24'000'000).intc(Intc::aia, 512)
        .console_uart(0xd401'7000, 2);
    return b;
}

// ---- Physical memory -------------------------------------------------------------------------

std::byte* HostMachine::phys(PhysAddr pa, std::uint64_t n)
{
    for (auto [b, len] : windows_)
        if (pa < b + len && pa + n > b) {
            fail(fmt("physical access to device window at %#llx", (unsigned long long)pa));
            return nullptr;
        }
    for (RamBank& b : banks_)
        if (pa >= b.base && n <= b.bytes && pa - b.base <= b.bytes - n) return b.host + (pa - b.base);
    fail(fmt("out-of-range physical access %#llx", (unsigned long long)pa));
    return nullptr;
}

std::optional<PhysAddr> HostMachine::phys_of(const void* p) const
{
    const auto* c = static_cast<const std::byte*>(p);
    for (const RamBank& b : banks_)
        if (c >= b.host && c < b.host + b.bytes) return b.base + PhysAddr(c - b.host);
    return std::nullopt;
}

bool HostMachine::read_phys64(PhysAddr pa, std::uint64_t& v) const
{
    for (const RamBank& b : banks_)
        if (pa >= b.base && pa + 8 <= b.base + b.bytes) {
            std::memcpy(&v, b.host + (pa - b.base), 8);
            return true;
        }
    return false;
}

PteReader HostMachine::reader() const
{
    return [this](PhysAddr pa, std::uint64_t& v) { return read_phys64(pa, v); };
}

void HostMachine::fail(std::string s)
{
    if (std::find(failures_.begin(), failures_.end(), s) == failures_.end()) failures_.push_back(std::move(s));
}

// ---- The driver ------------------------------------------------------------------------------

bool HostMachine::deliverable(std::uint32_t c) const
{
    const HostCore& k = cores_[c];
    if (!k.started) return false;
    for (const HostCore::PendingIpi& p : k.ipis)
        if (p.due_step <= steps_) return true;
    const std::uint64_t late = faults_.late_timers ? 1 : 0;
    if (k.timer_compare != ~0ull && k.timer_compare + late <= clock_.ticks()) return true;
    return intc_.deliverable(c) || (c == 0 && faults_.spurious_interrupt_line);
}

void HostMachine::deliver(std::uint32_t c)
{
    HostCore& k = cores_[c];
    Delivery d{Cause::interrupt, 0};
    auto ipi = std::find_if(k.ipis.begin(), k.ipis.end(), [&](const auto& p) { return p.due_step <= steps_; });
    const std::uint64_t late = faults_.late_timers ? 1 : 0;
    if (ipi != k.ipis.end()) {
        d = {Cause::ipi, std::uint32_t(ipi->kind)};
        k.ipis.erase(ipi);
        rec_.add(c, Kind::ipi_take, d.source);
    } else if (k.timer_compare != ~0ull && k.timer_compare + late <= clock_.ticks()) {
        d = {Cause::timer, 0};
        rec_.add(c, Kind::timer_fire, k.timer_compare, clock_.ticks());
        k.timer_compare = ~0ull;   // delivered once; the kernel arms the next
    }
    rec_.add(c, Kind::deliver, std::uint64_t(d.cause), d.source);
    if (!upcall_) {
        fail("an event was delivered with no upcall set");
        return;
    }
    current_ = c;
    k.idle = false;
    k.in_kernel = true;
    upcall_(c, d);
    k.in_kernel = false;
    after_delivery(c);
}

void HostMachine::after_delivery(std::uint32_t c)
{
    if (cores_[c].idle && queue_length_)
        if (std::uint32_t n = queue_length_(c); n > 0)
            fail(fmt("lost wakeup: core %u idled with %u runnable thread(s)", c, n));
    for (std::string& s : check_tlb()) fail(std::move(s));
}

void HostMachine::on_core(std::uint32_t core, const std::function<void()>& f)
{
    HostCore& k = cores_.at(core);
    if (!k.started) {
        fail(fmt("on_core(%u): the core has not started", core));
        return;
    }
    const std::uint32_t caller = current_;
    const bool was = k.in_kernel;
    current_ = core;
    k.in_kernel = true;
    f();
    k.in_kernel = was;
    current_ = caller;
}

void HostMachine::run_checks()
{
    for (std::string& s : check_tlb()) fail(std::move(s));
    for (std::uint32_t c = 0; c < cores_.size(); c++)
        if (cores_[c].idle && queue_length_)
            if (std::uint32_t n = queue_length_(c); n > 0)
                fail(fmt("lost wakeup: core %u idled with %u runnable thread(s)", c, n));
}

bool HostMachine::deliver_one(std::uint32_t core)
{
    if (core >= cores_.size() || !deliverable(core)) return false;
    steps_++;
    in_delivery_ = true;
    try {
        deliver(core);
    } catch (const Halted&) {
        cores_[core].in_kernel = false;
    }
    in_delivery_ = false;
    return true;
}

RunResult HostMachine::run_until(const std::function<bool()>& done, std::uint64_t max_steps)
{
    std::uint64_t n = 0;
    while (!panicked_ && !done()) {
        if (n++ >= max_steps) return RunResult::step_limit;
        std::vector<std::uint32_t> cand;
        for (std::uint32_t c = 0; c < cores_.size(); c++)
            if (deliverable(c)) cand.push_back(c);
        if (cand.empty()) {
            // Nothing to do now: move time to the earliest armed timer, else stop.
            std::uint64_t t = ~0ull;
            for (const HostCore& k : cores_)
                if (k.started && k.timer_compare != ~0ull) t = std::min(t, k.timer_compare);
            bool ipi_later = false;
            for (const HostCore& k : cores_) ipi_later = ipi_later || !k.ipis.empty();
            if (ipi_later) {   // delayed IPIs: the driver's steps are their clock
                steps_++;
                continue;
            }
            if (t == ~0ull) return done() ? RunResult::done : RunResult::quiescent;
            clock_.advance_to_ticks(t + (faults_.late_timers ? 1 : 0));
            continue;
        }
        std::uint32_t pick = cand.front();
        if (cfg_.shuffle) {
            rng_ ^= rng_ << 13;
            rng_ ^= rng_ >> 7;
            rng_ ^= rng_ << 17;
            pick = cand[rng_ % cand.size()];
        }
        deliver_one(pick);
    }
    return panicked_ ? RunResult::panicked : RunResult::done;
}

RunResult HostMachine::run_until_quiescent(std::uint64_t max_steps)
{
    const RunResult r = run_until([] { return false; }, max_steps);
    return r == RunResult::done ? RunResult::quiescent : r;
}

// ---- Checks ----------------------------------------------------------------------------------

std::vector<std::string> HostMachine::check_tlb() const
{
    std::vector<std::string> out;
    constexpr std::uint64_t perms = PTE_R | PTE_W | PTE_X | PTE_U;
    for (const HostCore& k : cores_)
        for (const TlbEntry& e : k.tlb.entries) {
            // T4: an entry under the number this core now runs, filled from another space: the
            // number was given again without the old generation's entries flushed.
            if (!e.global && k.root != 0 && e.asid == k.asid && e.root != k.root)
                out.push_back(fmt("asid %u reused with old-generation entries on core %u (va %#llx)", e.asid, k.id,
                                  (unsigned long long)e.page));
            // T5: a global entry the kernel tables no longer allow: a kernel mapping changed and no
            // global flush reached this core.
            if (e.global) {
                const Walk w = walk(reader(), cfg_.paging, e.root, e.page);
                if (!w.ok || pte_pa(w.pte) != pte_pa(e.pte) || (e.pte & perms & ~w.pte) != 0)
                    out.push_back(fmt("kernel mapping changed without a global flush: core %u va %#llx", k.id,
                                      (unsigned long long)e.page));
            }
        }
    if (freed_.empty()) return out;
    for (const HostCore& k : cores_) {
        for (const TlbEntry& e : k.tlb.entries) {   // T1
            if (e.global) continue;   // the direct map covers every frame, freed or not; T5 covers kernel entries
            const std::uint64_t first = pte_pa(e.pte) >> 12, n = leaf_bytes(e.level) >> 12;
            auto it = freed_.lower_bound(first);
            if (it != freed_.end() && it->first < first + n)
                out.push_back(fmt("stale translation: core %u asid %u va %#llx -> pfn %#llx (freed at seq %llu)",
                                  k.id, e.asid, (unsigned long long)(e.page + ((it->first - first) << 12)),
                                  (unsigned long long)it->first, (unsigned long long)it->second));
        }
        for (const Tlb::NonLeaf& t : k.tlb.cached_nonleaf)   // T3
            if (freed_.count(t.table >> 12))
                out.push_back(fmt("freed table frame %#llx still cached by core %u",
                                  (unsigned long long)(t.table >> 12), k.id));
    }
    return out;
}

std::vector<std::string> HostMachine::check_unmapped(std::uint16_t asid, VirtAddr va, std::uint64_t len) const
{
    // T2: no core may hold an entry for the range wider than what the tables now allow.
    std::vector<std::string> out;
    constexpr std::uint64_t perms = PTE_R | PTE_W | PTE_X | PTE_U;
    for (const HostCore& k : cores_)
        for (const TlbEntry& e : k.tlb.entries) {
            if (e.global || e.asid != asid) continue;
            if (e.page >= va + len || e.page + leaf_bytes(e.level) <= va) continue;
            const Walk w = walk(reader(), cfg_.paging, e.root, e.page);
            const bool wider = !w.ok || pte_pa(w.pte) != pte_pa(e.pte) || (e.pte & perms & ~w.pte) != 0;
            if (wider)
                out.push_back(fmt("stale entry after unmap/protect: core %u asid %u va %#llx", k.id, asid,
                                  (unsigned long long)e.page));
        }
    return out;
}

std::string HostMachine::report() const
{
    std::string s;
    for (const std::string& f : failures_) s += "  " + f + "\n";
    s += fmt("  seed %llu, %llu records (%llu dropped); the last 200:\n", (unsigned long long)cfg_.seed,
             (unsigned long long)rec_.mark(), (unsigned long long)rec_.dropped());
    return s + rec_.dump_last(200);
}

// ---- The Crucible side -----------------------------------------------------------------------

void HostMachine::timer_arm(std::uint64_t ticks)
{
    HostCore& k = cores_.at(current_);
    k.timer_compare = ticks;
    if (cfg_.has(Feature::sstc))
        rec_.add(current_, Kind::timer_arm, ticks);
    else
        rec_.add(current_, Kind::sbi_call, 0x54494D45 /* TIME */, 0, ticks);
}

void HostMachine::switch_space(PhysAddr root, std::uint16_t asid)
{
    HostCore& k = cores_.at(current_);
    k.root = root;
    k.asid = asid;
    rec_.add(current_, Kind::satp_write, root, asid);
}

void HostMachine::sfence(std::optional<std::uint16_t> asid, std::optional<VirtAddr> va)
{
    cores_.at(current_).tlb.flush(asid, va);
    rec_.add(current_, va || asid ? Kind::sfence : Kind::sfence_all, asid.value_or(0xFFFF), va.value_or(~0ull));
}

void HostMachine::send_ipi(std::uint64_t mask, Ipi kind)
{
    for (std::uint32_t c = 0; c < cores_.size(); c++) {
        if (!(mask >> c & 1)) continue;
        rec_.add(current_, cfg_.intc == Intc::aia ? Kind::ipi_send : Kind::sbi_call, c, std::uint64_t(kind));
        if (kind == Ipi::shootdown && faults_.drop_shootdowns) {
            rec_.add(current_, Kind::fault_injected, 1 /* drop_shootdowns */, c);
            continue;
        }
        cores_[c].ipis.push_back({kind, steps_ + faults_.ipi_delay_steps});
    }
}

void HostMachine::line_mask(std::uint32_t line)
{
    intc_.mask(line);
    rec_.add(current_, Kind::line_mask, line);
}

void HostMachine::line_unmask(std::uint32_t line)
{
    intc_.unmask(line);
    rec_.add(current_, Kind::line_unmask, line);
}

void HostMachine::line_route(std::uint32_t line, std::uint32_t core) { intc_.route(line, core); }

std::optional<std::uint32_t> HostMachine::claim()
{
    if (current_ == 0 && faults_.spurious_interrupt_line) {
        const std::uint32_t l = *faults_.spurious_interrupt_line;
        faults_.spurious_interrupt_line.reset();
        rec_.add(current_, Kind::fault_injected, 2 /* spurious */, l);
        return l;
    }
    auto l = intc_.claim(current_);
    rec_.add(current_, Kind::line_claim, l.value_or(0));
    return l;
}

void HostMachine::complete(std::uint32_t line)
{
    intc_.complete(current_, line);
    rec_.add(current_, Kind::line_complete, line);
}

void HostMachine::idle()
{
    cores_.at(current_).idle = true;
    rec_.add(current_, Kind::idle);
}

void HostMachine::console_write(std::string_view s)
{
    console_ += s;
    rec_.add(current_, Kind::console, s.size());
    if (std::getenv("KAOS_HOST_VERBOSE")) std::fwrite(s.data(), 1, s.size(), stderr);
}

void HostMachine::halt(std::string_view reason)
{
    panicked_ = true;
    panic_message_ = reason;
    rec_.add(current_, Kind::panic);
    if (in_delivery_) throw Halted{};
    std::fprintf(stderr, "Crucible-Host: halt outside a delivery: %.*s\n", int(reason.size()), reason.data());
    std::abort();
}

bool HostMachine::start_core(std::uint32_t core, CoreEntry entry)
{
    if (core >= cores_.size()) {
        fail(fmt("start_core of core %u, which does not exist", core));
        return false;
    }
    rec_.add(current_, Kind::core_start, core);
    if (faults_.fail_core_start[core]) {
        rec_.add(current_, Kind::fault_injected, 3 /* fail_core_start */, core);
        return false;
    }
    HostCore& k = cores_[core];
    k.started = true;
    intc_.core_started(core);
    const std::uint32_t caller = current_;
    current_ = core;
    k.in_kernel = true;
    entry(core);   // sequential mode: the secondary entry runs now, on its core
    k.in_kernel = false;
    current_ = caller;
    return true;
}

void HostMachine::note_frame_free(std::uint64_t pfn)
{
    freed_[pfn] = rec_.add(current_, Kind::frame_free, pfn);
}

void HostMachine::note_frame_alloc(std::uint64_t pfn)
{
    freed_.erase(pfn);
    rec_.add(current_, Kind::frame_alloc, pfn);
}

void HostMachine::cache_event(Kind k, std::uintptr_t addr, std::uint64_t len)
{
    const std::optional<PhysAddr> pa = phys_of(reinterpret_cast<const void*>(addr));
    rec_.add(current_, k, pa.value_or(addr), len, pa ? 1 : 0);
}

void HostMachine::cache_range(Kind k, const void* p, std::uint64_t len)
{
    const std::optional<PhysAddr> pa = phys_of(p);
    if (!pa) return;
    switch (k) {
        case Kind::cbo_clean: dma_.cbo_clean(*pa, len); break;
        case Kind::cbo_flush: dma_.cbo_flush(*pa, len); break;
        case Kind::cbo_inval: dma_.cbo_inval(*pa, len); break;
        case Kind::cbo_zero: dma_.cpu_write(*pa, len); break;
        default: break;
    }
}

std::optional<PhysAddr> HostMachine::translate(std::uint32_t core, VirtAddr va, bool write, bool exec, bool user)
{
    HostCore& k = cores_.at(core);
    std::uint64_t pte;
    PhysAddr pa;
    if (const TlbEntry* e = k.tlb.lookup(k.asid, va)) {
        pte = e->pte;
        pa = pte_pa(e->pte) | (va - e->page);
    } else {
        const Walk w = walk(reader(), cfg_.paging, k.root, va);
        if (!w.ok) return std::nullopt;
        for (std::uint8_t i = 0; i < w.ntables; i++) k.tlb.cached_nonleaf.push_back({k.asid, w.tables[i]});
        k.tlb.insert({k.asid, bool(w.pte & PTE_G), va & ~(leaf_bytes(w.level) - 1), w.level, w.pte, k.root,
                      rec_.mark()});
        pte = w.pte;
        pa = w.pa;
    }
    if ((write && !(pte & PTE_W)) || (exec && !(pte & PTE_X)) || (!write && !exec && !(pte & PTE_R)) ||
        (user != bool(pte & PTE_U)))
        return std::nullopt;
    return pa;
}

void HostMachine::resume_user(std::uint32_t core)
{
    HostCore& k = cores_.at(core);
    if (!cfg_.tlb_prefetch || k.root == 0) return;
    const std::uint64_t seq = rec_.mark();
    for_each_leaf(reader(), cfg_.paging, k.root, [&](VirtAddr va, const Walk& w) {
        for (std::uint8_t i = 0; i < w.ntables; i++) k.tlb.cached_nonleaf.push_back({k.asid, w.tables[i]});
        k.tlb.insert({k.asid, bool(w.pte & PTE_G), va, w.level, w.pte, k.root, seq});
    });
}

}  // namespace kaos::crucible::host
