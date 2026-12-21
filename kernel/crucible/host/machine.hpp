// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Crucible-Host's machine (LLD-01.8 §3.1, §4.1-§4.9): fake RAM, virtual cores, a virtual clock,
// the MMU and TLB model, the interrupt controller, the DMA model, fault injection, the recorder,
// and the sequential driver that delivers one event at a time to the kernel's upcall.
//
// The Crucible functions the core will call are methods here, acting on the current core; each
// group's free function in kernel/core/crucible.hpp is a one-line call to current_machine() when
// its owning row lands (LLD-01.8 §5.1), so no signature is fixed here ahead of its owner.
//
// Until the core's trap entry exists (M2.trap), the upcall is a test's stand-in for
// kaos::core::enter: it receives the core and what is delivered, and acts as the kernel would.
// Only the sequential mode exists so far.
#pragma once

#include <bitset>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <facts/facts.hpp>

#include "config.hpp"
#include "dma_model/dma_model.hpp"
#include "intc.hpp"
#include "recorder.hpp"
#include "tlb.hpp"

namespace kaos::crucible::host {

// ---- §4.3 ----------------------------------------------------------------------------------
class VirtualClock {
public:
    explicit VirtualClock(std::uint64_t hz = 10'000'000) : hz_(hz) {}
    std::uint64_t ticks() const;                   // what rdtime returns, drift applied
    Nanos now_ns() const { return Nanos(__uint128_t(ticks()) * 1'000'000'000 / hz_); }
    void advance(Nanos ns) { true_ += std::uint64_t(__uint128_t(ns) * hz_ / 1'000'000'000); }
    void advance_to_ticks(std::uint64_t t);        // in the core's (drifted) ticks; never backwards
    void set_drift_ppm(std::int32_t ppm) { drift_ = ppm; }
    std::uint64_t hz() const { return hz_; }

private:
    std::uint64_t hz_;
    std::uint64_t true_ = 0;
    std::int32_t drift_ = 0;
};

// ---- §4.9 ----------------------------------------------------------------------------------
struct FaultPlan {
    std::bitset<64> fail_core_start;                    // HSM hart_start fails for these cores
    std::optional<std::uint32_t> spurious_interrupt_line;   // the next claim returns this, nothing pending
    std::int32_t timer_drift_ppm = 0;
    bool late_timers = false;                           // timers fire one tick late
    std::uint32_t ipi_delay_steps = 0;                  // IPIs deliverable only after n driver steps
    bool drop_shootdowns = false;                       // shootdown IPIs are sent but never arrive
};

// IPI kinds (LLD-01.4's; the bit numbers are this model's).
enum class Ipi : std::uint32_t { kick = 0, shootdown = 1, icache = 2, stop = 3 };

enum class Cause : std::uint8_t { start, ipi, timer, interrupt };
struct Delivery {
    Cause cause;
    std::uint32_t source;       // the IPI kind; 0 otherwise
};
// Stands for kaos::core::enter(core, cause, frame) until M2.trap.
using Upcall = std::function<void(std::uint32_t core, const Delivery&)>;
using CoreEntry = void (*)(std::uint32_t core);

enum class RunResult : std::uint8_t { done, quiescent, step_limit, panicked };
const char* run_result_name(RunResult r);

struct HostCore {
    std::uint32_t id;
    std::uint64_t hartid;
    bool started = false;
    std::uint64_t timer_compare = ~0ull;  // ~0: disarmed
    bool idle = false;
    bool in_kernel = false;
    PhysAddr root = 0;                    // satp's root, ASID; 0: bare
    std::uint16_t asid = 0;
    Tlb tlb;
    struct PendingIpi {
        Ipi kind;
        std::uint64_t due_step;
    };
    std::deque<PendingIpi> ipis;
};

class HostMachine {
public:
    explicit HostMachine(Config c);
    ~HostMachine();
    HostMachine(const HostMachine&) = delete;
    HostMachine& operator=(const HostMachine&) = delete;

    // §4.2: the devicetree (the writer's, or Config::dtb_file) through the real reader. Core 0
    // is the boot core and is started.
    kaos::boot::ParseResult boot();
    const kaos::boot::BootFacts& facts() const { return *facts_; }
    std::span<const std::uint8_t> dtb() const { return dtb_; }

    // ---- Driving (§4.1, §5.2) ----
    void set_upcall(Upcall u) { upcall_ = std::move(u); }
    // The core's run-queue length, for the lost-wakeup check (LLD-02.5's debug_queue_length).
    void set_queue_length(std::function<std::uint32_t(std::uint32_t)> f) { queue_length_ = std::move(f); }
    // Drops the upcall and the queue hook (they may refer to a test body's locals).
    void detach_hooks()
    {
        upcall_ = nullptr;
        queue_length_ = nullptr;
    }
    RunResult run_until(const std::function<bool()>& done, std::uint64_t max_steps = 1'000'000);
    RunResult run_until_quiescent(std::uint64_t max_steps = 1'000'000);
    bool deliver_one(std::uint32_t core);   // false: nothing to deliver on it
    // Runs `f` as kernel code on `core` (it must have started): what a test does to act as the
    // core between deliveries, until the core's own code exists.
    void on_core(std::uint32_t core, const std::function<void()>& f);
    // Runs the automatic checks now (they also run after every delivery) into failures().
    void run_checks();

    // ---- Inputs ----
    VirtualClock& clock() { return clock_; }
    IntcModel& intc() { return intc_; }
    DmaModel& dma() { return dma_; }
    FaultPlan& faults() { return faults_; }
    void add_device_window(PhysAddr base, std::uint64_t len) { windows_.push_back({base, len}); }

    // ---- Observations ----
    const Config& config() const { return cfg_; }
    const Recorder& record() const { return rec_; }
    std::string_view console() const { return console_; }
    bool panicked() const { return panicked_; }
    std::string_view panic_message() const { return panic_message_; }
    const HostCore& core(std::uint32_t i) const { return cores_.at(i); }
    std::uint32_t current_core() const { return current_; }
    std::uint64_t steps() const { return steps_; }

    // ---- Checks (§4.4, §4.6, §4.8): each returns its findings; the automatic ones (T1, T3,
    // lost wakeups, physical accesses) are also collected in failures() after every delivery.
    std::vector<std::string> check_tlb() const;                       // T1, T3, T4, T5
    std::vector<std::string> check_unmapped(std::uint16_t asid, VirtAddr va, std::uint64_t len) const;  // T2
    std::vector<std::string> check_lines() const { return intc_.check(); }
    std::vector<std::string> check_dma() const { return dma_.violations(); }
    const std::vector<std::string>& failures() const { return failures_; }
    std::string report() const;                                       // failures, seed, last 200 records

    // ---- Physical memory (§3.2) ----
    // A host pointer to [pa, pa + n), or nullptr (recorded as a failure) outside RAM or in a
    // device window.
    std::byte* phys(PhysAddr pa, std::uint64_t n = 1);
    std::optional<PhysAddr> phys_of(const void* p) const;
    bool read_phys64(PhysAddr pa, std::uint64_t& v) const;            // no failure recorded

    // ---- The Crucible side, on the current core ----
    std::uint64_t time_now() const { return clock_.ticks(); }
    void timer_arm(std::uint64_t ticks);
    void switch_space(PhysAddr root, std::uint16_t asid);
    void sfence(std::optional<std::uint16_t> asid, std::optional<VirtAddr> va);   // sfence.vma
    void send_ipi(std::uint64_t core_mask, Ipi kind);
    void line_mask(std::uint32_t line);
    void line_unmask(std::uint32_t line);
    void line_route(std::uint32_t line, std::uint32_t core);
    std::optional<std::uint32_t> claim();
    void complete(std::uint32_t line);
    void idle();
    void console_write(std::string_view s);
    [[noreturn]] void halt(std::string_view reason);
    bool start_core(std::uint32_t core, CoreEntry entry);
    void note_frame_free(std::uint64_t pfn);
    void note_frame_alloc(std::uint64_t pfn);
    // From crucible/host/cache.cpp: one record per block (or per fence), and the maintenance's
    // whole range for the DMA model, which warns about partial blocks.
    void cache_event(Kind k, std::uintptr_t addr, std::uint64_t len);
    void cache_range(Kind k, const void* p, std::uint64_t len);
    // The hardware's part: a translation on the core's behalf (a user access, a user copy),
    // filling its TLB. nullopt: a page fault.
    std::optional<PhysAddr> translate(std::uint32_t core, VirtAddr va, bool write, bool exec, bool user);
    // A return to user mode on `core`: in prefetch mode, every valid leaf enters its TLB.
    void resume_user(std::uint32_t core);

private:
    struct RamBank {
        PhysAddr base;
        std::uint64_t bytes;
        std::byte* host;     // [host, host + bytes), with a guard page each side
        std::size_t map_len;
    };
    bool deliverable(std::uint32_t core) const;
    void deliver(std::uint32_t core);
    void after_delivery(std::uint32_t core);
    void fail(std::string s);
    PteReader reader() const;

    Config cfg_;
    std::vector<RamBank> banks_;
    std::vector<std::pair<PhysAddr, std::uint64_t>> windows_;
    std::vector<HostCore> cores_;
    VirtualClock clock_;
    IntcModel intc_;
    DmaModel dma_;
    Recorder rec_;
    FaultPlan faults_;
    std::string console_;
    std::vector<std::uint8_t> dtb_;
    std::unique_ptr<kaos::boot::BootFacts> facts_;
    Upcall upcall_;
    std::function<std::uint32_t(std::uint32_t)> queue_length_;
    std::map<std::uint64_t, std::uint64_t> freed_;     // pfn -> sequence of its free
    std::vector<std::string> failures_;
    std::uint32_t current_ = ~0u;
    std::uint64_t steps_ = 0;
    std::uint64_t rng_;
    bool panicked_ = false;
    std::string panic_message_;
    bool in_delivery_ = false;
};

// The machine of the calling thread (set by HostMachine's constructor, cleared by its
// destructor), or nullptr.
HostMachine* current_machine();

// §4.7
class MachineBuilder {
public:
    MachineBuilder& cores(std::uint32_t n) { c_.cores = n; return *this; }
    MachineBuilder& ram(PhysAddr base, std::uint64_t bytes) { c_.ram = {{base, bytes}}; return *this; }
    MachineBuilder& ram_bank(PhysAddr base, std::uint64_t bytes) { c_.ram.push_back({base, bytes}); return *this; }
    MachineBuilder& reserved(PhysAddr base, std::uint64_t bytes) { c_.reserved.push_back({base, bytes}); return *this; }
    MachineBuilder& paging(Paging p) { c_.paging = p; return *this; }
    MachineBuilder& feature(Feature f, bool on);
    MachineBuilder& vlen(std::uint32_t bits) { c_.vlen = bits; return *this; }
    MachineBuilder& intc(Intc k, std::uint32_t sources) { c_.intc = k; c_.intc_sources = sources; return *this; }
    MachineBuilder& timebase(std::uint64_t hz) { c_.timebase_hz = hz; return *this; }
    MachineBuilder& console_uart(PhysAddr pa, std::uint32_t reg_shift) { c_.uart = pa; c_.uart_reg_shift = reg_shift; return *this; }
    MachineBuilder& dtb_from_file(const std::string& path, std::uint64_t boot_hart = 0)
    {
        c_.dtb_file = path;
        c_.dtb_boot_hart = boot_hart;
        return *this;
    }
    MachineBuilder& mode(Mode m) { c_.mode = m; return *this; }
    MachineBuilder& seed(std::uint64_t s) { c_.seed = s; return *this; }
    MachineBuilder& shuffle(bool on) { c_.shuffle = on; return *this; }
    MachineBuilder& tlb_prefetch(bool on) { c_.tlb_prefetch = on; return *this; }
    MachineBuilder& evict_rate_ppm(std::uint32_t ppm) { c_.evict_rate_ppm = ppm; return *this; }
    const Config& config() const { return c_; }
    std::unique_ptr<HostMachine> build() const { return std::make_unique<HostMachine>(c_); }

    static MachineBuilder qemu_virt();   // 4 cores, 256 MiB at 2 GiB, PLIC, 10 MHz
    static MachineBuilder k1();          // 8 cores, split RAM at 0 and 4 GiB, 24 MHz, PLIC
    static MachineBuilder k3();          // 8 cores, RAM at 4 GiB, 24 MHz, AIA

private:
    Config c_;
};

}  // namespace kaos::crucible::host
