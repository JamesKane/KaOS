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
// set_core() gives the machine the kernel: `enter`, called with the frame of the user thread the
// core was running (scripts: user.hpp), and `wake`, for an event that ends the idle loop's wfi.
// A test without a kernel sets an upcall instead, which plays both.
//
// The sequential mode delivers one step at a time on the test's thread. The threaded mode runs
// each started core on a host thread of its own (run_threaded): the kernel's code runs in
// parallel, and what is the machine's own is under one mutex.
#pragma once

#include "config.hpp"
#include "dma_model/dma_model.hpp"
#include "intc.hpp"
#include "recorder.hpp"
#include "tlb.hpp"
#include "user.hpp"

#include <bitset>
#include <cstdint>
#include <deque>
#include <facts/facts.hpp>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::crucible::host {

// ---- §4.3 ----------------------------------------------------------------------------------
class VirtualClock
{
  public:
	explicit VirtualClock(std::uint64_t hz = 10'000'000) : hz_(hz) {}
	std::uint64_t ticks() const; // what rdtime returns, drift applied
	Nanos now_ns() const { return Nanos(__uint128_t(ticks()) * 1'000'000'000 / hz_); }
	void advance(Nanos ns) { true_ += std::uint64_t(__uint128_t(ns) * hz_ / 1'000'000'000); }
	void advance_to_ticks(std::uint64_t t); // in the core's (drifted) ticks; never backwards
	void set_drift_ppm(std::int32_t ppm) { drift_ = ppm; }
	std::uint64_t hz() const { return hz_; }

  private:
	std::uint64_t hz_;
	std::uint64_t true_ = 0;
	std::int32_t drift_ = 0;
};

// ---- §4.9 ----------------------------------------------------------------------------------
struct FaultPlan {
	std::bitset<64> fail_core_start; // HSM hart_start fails for these cores
	std::optional<std::uint32_t>
	    spurious_interrupt_line; // the next claim returns this, nothing pending
	std::int32_t timer_drift_ppm = 0;
	bool late_timers = false;                   // timers fire one tick late
	std::uint32_t ipi_delay_steps = 0;          // IPIs deliverable only after n driver steps
	bool drop_shootdowns = false;               // shootdown IPIs are sent but never arrive
	std::optional<VirtAddr> user_copy_fault_at; // a user copy faults here though mapped
};

// IPI kinds (LLD-01.4's; the bit numbers are this model's).
enum class Ipi : std::uint32_t { kick = 0, shootdown = 1, icache = 2, stop = 3 };

enum class Cause : std::uint8_t { start, ipi, timer, interrupt };
struct Delivery {
	Cause cause;
	std::uint32_t source; // the IPI kind; 0 otherwise
};
// Stands for the kernel in a test that has none.
using Upcall = std::function<void(std::uint32_t core, const Delivery&)>;
// kaos::core::enter, and the idle loop's dispatch: `cause` is what U-mode would have seen.
using EnterFn = std::function<void(std::uint32_t core, const rv64::Cause&, rv64::Frame&)>;
using WakeFn = std::function<void(std::uint32_t core, const rv64::Cause&)>;
using CoreEntry = void (*)(std::uint32_t core);

enum class RunResult : std::uint8_t { done, quiescent, step_limit, panicked };
const char* run_result_name(RunResult r);

struct HostCore {
	std::uint32_t id = 0;
	std::uint64_t hartid = 0;
	bool started = false;
	std::uint64_t timer_compare = ~0ull; // ~0: disarmed
	bool idle = false;
	bool in_kernel = false;
	PhysAddr root = 0; // satp's root, ASID; 0: bare
	std::uint16_t asid = 0;
	Tlb tlb;
	struct PendingIpi {
		Ipi kind;
		std::uint64_t due_step;
	};
	std::deque<PendingIpi> ipis;
	rv64::Frame* user = nullptr; // the frame last resumed, while its thread runs
};

// ---- LLD-12.2 §4.1: programs in place of scripts. Every call is from the core's own thread. ----
class UserPort
{
  public:
	struct Trap {
		std::uint64_t scause, stval;
	};
	UserPort() = default;
	UserPort(const UserPort&) = delete;
	UserPort& operator=(const UserPort&) = delete;
	virtual ~UserPort() = default;
	// Runs the thread of `f` until it traps, with its registers in `f`; nullopt: an event for the
	// core came first, and the thread has stopped.
	virtual std::optional<Trap> run(std::uint32_t core, rv64::Frame& f) = 0;
	// wfi: returns when there may be an event.
	virtual void idle(std::uint32_t core) = 0;
	virtual void kick(std::uint32_t core) = 0; // from any thread
	virtual void space(PhysAddr root, std::uint16_t asid) = 0;
	// sfence.vma, for `n` pages, or for all addresses if n is 0. No asid: every space.
	virtual void flush(std::optional<std::uint16_t> asid, const VirtAddr* va, std::uint32_t n) = 0;
	virtual std::uint64_t ticks() const = 0;
};

class HostMachine
{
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
	void set_queue_length(std::function<std::uint32_t(std::uint32_t)> f)
	{
		queue_length_ = std::move(f);
	}
	void set_core(EnterFn enter, WakeFn wake)
	{
		enter_ = std::move(enter);
		wake_ = std::move(wake);
	}
	// The script of the next thread first resumed at `pc`. Several at one pc bind in order.
	void script_for_entry(VirtAddr pc, std::unique_ptr<UserThread> script)
	{
		const Guard g(*this);
		scripts_[pc].push_back(std::move(script));
	}
	// Virtual time each user step takes.
	void set_user_step(Nanos ns) { user_step_ns_ = ns; }
	// Drops the upcall and the queue hook (they may refer to a test body's locals).
	void detach_hooks()
	{
		upcall_ = nullptr;
		enter_ = nullptr;
		wake_ = nullptr;
		queue_length_ = nullptr;
	}
	RunResult run_until(const std::function<bool()>& done, std::uint64_t max_steps = 1'000'000);
	RunResult run_until_quiescent(std::uint64_t max_steps = 1'000'000);
	bool deliver_one(std::uint32_t core); // false: nothing to deliver on it
	// Mode::threaded: each started core on its own host thread, until `done` (called by every
	// core's thread) or `limit` steps on one core. False: a core reached the limit or panicked.
	bool run_threaded(const std::function<bool()>& done, std::uint64_t limit = 10'000'000);
	// With a port, before the first resume: the TLB model, the scripts and the virtual clock are
	// off, and the walks for user copies read the tables themselves.
	void set_user_port(UserPort* p) { port_ = p; }
	// Mode::threaded with a port: the calling thread is `core` until `stop`.
	void run_core(std::uint32_t core, const std::function<bool()>& stop);
	bool event_due(std::uint32_t core) const { return deliverable(core); }
	std::uint64_t timer_of(std::uint32_t core) const // ~0: disarmed
	{
		const Guard g(*this);
		return cores_.at(core).timer_compare;
	}
	// The leaf for `va` below `root`, by the tables alone.
	Walk walk_tables(PhysAddr root, VirtAddr va) const
	{
		return walk(reader(), cfg_.paging, root, va);
	}
	// Runs `f` as kernel code on `core` (it must have started): what a test does to act as the
	// core between deliveries, until the core's own code exists.
	void on_core(std::uint32_t core, const std::function<void()>& f);
	// T5 walks these tables, the kernel's own, rather than the root an entry was filled from: that
	// root may belong to a space that is gone.
	void set_kernel_root(PhysAddr root) { kernel_root_ = root; }
	// Runs the automatic checks now (they also run after every delivery) into failures().
	void run_checks();

	// ---- Inputs ----
	VirtualClock& clock() { return clock_; }
	IntcModel& intc() { return intc_; }
	DmaModel& dma() { return dma_; }
	FaultPlan& faults() { return faults_; }
	void wire(std::uint32_t line, bool up, bool level); // a device's, from any thread
	void add_device_window(PhysAddr base, std::uint64_t len) { windows_.push_back({base, len}); }

	// ---- Observations ----
	const Config& config() const { return cfg_; }
	const Recorder& record() const { return rec_; }
	std::string_view console() const { return console_; }
	bool panicked() const { return panicked_; }
	std::string_view panic_message() const { return panic_message_; }
	const HostCore& core(std::uint32_t i) const { return cores_.at(i); }
	std::uint32_t current_core() const;
	std::uint64_t steps() const { return steps_; }

	// ---- Checks (§4.4, §4.6, §4.8): each returns its findings; the automatic ones (T1, T3,
	// lost wakeups, physical accesses) are also collected in failures() after every delivery.
	std::vector<std::string> check_tlb() const; // T1, T3, T4, T5
	std::vector<std::string> check_unmapped(std::uint16_t asid, VirtAddr va,
	                                        std::uint64_t len) const; // T2
	std::vector<std::string> check_lines() const { return intc_.check(); }
	std::vector<std::string> check_dma() const { return dma_.violations(); }
	const std::vector<std::string>& failures() const { return failures_; }
	std::string report() const; // failures, seed, last 200 records

	// ---- Physical memory (§3.2) ----
	// A host pointer to [pa, pa + n), or nullptr (recorded as a failure) outside RAM or in a
	// device window.
	std::byte* phys(PhysAddr pa, std::uint64_t n = 1);
	std::optional<PhysAddr> phys_of(const void* p) const;
	bool read_phys64(PhysAddr pa, std::uint64_t& v) const; // no failure recorded

	// ---- The Crucible side, on the current core ----
	std::uint64_t time_now() const
	{
		const Guard g(*this);
		return port_ ? port_->ticks() : clock_.ticks();
	}
	void timer_arm(std::uint64_t ticks);
	void switch_space(PhysAddr root, std::uint16_t asid);
	void sfence(std::optional<std::uint16_t> asid, std::optional<VirtAddr> va); // sfence.vma
	void sfence(std::optional<std::uint16_t> asid, const VirtAddr* va, std::uint32_t n);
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
	std::optional<PhysAddr> translate(std::uint32_t core, VirtAddr va, bool write, bool exec,
	                                  bool user);
	// A return to user mode on `core`: in prefetch mode, every valid leaf enters its TLB.
	void resume_user(std::uint32_t core);
	// The kernel's return to the user thread whose state is `f` (§4.5).
	void resume_user(std::uint32_t core, rv64::Frame& f);
	// The kernel's user copies, through the current core's TLB and tables, one page at a time.
	// The faulting address, or nullopt when all was copied.
	std::optional<VirtAddr> user_copy_from(void* dst, VirtAddr src, std::uint64_t n);
	std::optional<VirtAddr> user_copy_to(VirtAddr dst, const void* src, std::uint64_t n);

  private:
	struct RamBank {
		PhysAddr base;
		std::uint64_t bytes;
		std::byte* host; // [host, host + bytes), with a guard page each side
		std::size_t map_len;
	};
	// The machine's own state, in threaded mode.
	class Guard
	{
	  public:
		explicit Guard(const HostMachine& m) : m_(m.cfg_.mode == Mode::threaded ? &m.mu_ : nullptr)
		{
			if (m_) {
				m_->lock();
			}
		}
		Guard(const Guard&) = delete;
		Guard& operator=(const Guard&) = delete;
		~Guard()
		{
			if (m_) {
				m_->unlock();
			}
		}

	  private:
		std::recursive_mutex* m_;
	};
	bool deliverable(std::uint32_t core) const; // an event: an IPI, a timer, an interrupt
	bool user_ready(std::uint32_t core) const;  // a user thread with something to do
	void deliver(std::uint32_t core);
	void user_step(std::uint32_t core);
	void port_step(std::uint32_t core, rv64::Frame& f);
	void kernel_entry(std::uint32_t core, const std::function<void()>& f);
	std::optional<VirtAddr> user_copy(std::byte* k, VirtAddr u, std::uint64_t n, bool to_user);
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
	mutable std::recursive_mutex mu_;
	Upcall upcall_;
	UserPort* port_ = nullptr;
	EnterFn enter_;
	WakeFn wake_;
	struct Script {
		std::unique_ptr<UserThread> thread;
		std::optional<UserStep> retry; // an access that faulted: done again on the next resume
		std::optional<UserStep> call;  // the last call: made again if the kernel rewound it
		std::optional<std::uint64_t> loaded; // the last load's value
		bool over = false;
		std::uint64_t call_pc = 0; // where `call` was made
	};
	std::map<VirtAddr, std::deque<std::unique_ptr<UserThread>>> scripts_; // by entry pc
	std::map<const rv64::Frame*, Script> bound_;
	Nanos user_step_ns_ = 1000;
	std::uint32_t last_user_ = 0; // user steps go round the cores
	std::function<std::uint32_t(std::uint32_t)> queue_length_;
	PhysAddr kernel_root_ = 0;                     // 0: not told
	std::map<std::uint64_t, std::uint64_t> freed_; // pfn -> sequence of its free
	std::vector<std::string> failures_;
	std::uint64_t steps_ = 0;
	std::uint64_t rng_;
	bool panicked_ = false;
	std::string panic_message_;
};

// The machine of the calling thread (set by HostMachine's constructor, cleared by its
// destructor), or nullptr.
HostMachine* current_machine();

// §4.7
class MachineBuilder
{
  public:
	MachineBuilder& cores(std::uint32_t n)
	{
		c_.cores = n;
		return *this;
	}
	MachineBuilder& ram(PhysAddr base, std::uint64_t bytes)
	{
		c_.ram = {{base, bytes}};
		return *this;
	}
	MachineBuilder& ram_bank(PhysAddr base, std::uint64_t bytes)
	{
		c_.ram.push_back({base, bytes});
		return *this;
	}
	MachineBuilder& reserved(PhysAddr base, std::uint64_t bytes)
	{
		c_.reserved.push_back({base, bytes});
		return *this;
	}
	MachineBuilder& paging(Paging p)
	{
		c_.paging = p;
		return *this;
	}
	MachineBuilder& feature(Feature f, bool on);
	MachineBuilder& vlen(std::uint32_t bits)
	{
		c_.vlen = bits;
		return *this;
	}
	MachineBuilder& intc(Intc k, std::uint32_t sources)
	{
		c_.intc = k;
		c_.intc_sources = sources;
		return *this;
	}
	MachineBuilder& timebase(std::uint64_t hz)
	{
		c_.timebase_hz = hz;
		return *this;
	}
	MachineBuilder& console_uart(PhysAddr pa, std::uint32_t reg_shift)
	{
		c_.uart = pa;
		c_.uart_reg_shift = reg_shift;
		return *this;
	}
	MachineBuilder& dtb_from_file(const std::string& path, std::uint64_t boot_hart = 0)
	{
		c_.dtb_file = path;
		c_.dtb_boot_hart = boot_hart;
		return *this;
	}
	MachineBuilder& mode(Mode m)
	{
		c_.mode = m;
		return *this;
	}
	MachineBuilder& seed(std::uint64_t s)
	{
		c_.seed = s;
		return *this;
	}
	MachineBuilder& shuffle(bool on)
	{
		c_.shuffle = on;
		return *this;
	}
	MachineBuilder& tlb_prefetch(bool on)
	{
		c_.tlb_prefetch = on;
		return *this;
	}
	MachineBuilder& evict_rate_ppm(std::uint32_t ppm)
	{
		c_.evict_rate_ppm = ppm;
		return *this;
	}
	const Config& config() const { return c_; }
	std::unique_ptr<HostMachine> build() const { return std::make_unique<HostMachine>(c_); }

	static MachineBuilder qemu_virt(); // 4 cores, 256 MiB at 2 GiB, PLIC, 10 MHz
	static MachineBuilder k1();        // 8 cores, split RAM at 0 and 4 GiB, 24 MHz, PLIC
	static MachineBuilder k3();        // 8 cores, RAM at 4 GiB, 24 MHz, AIA

  private:
	Config c_;
};

} // namespace kaos::crucible::host
