// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "machine.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fdt_writer/fdt_writer.hpp>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <sys/mman.h>
#include <thread>
#include <utility>

namespace kaos::crucible::host {

namespace {
thread_local HostMachine* t_current = nullptr;
thread_local std::uint32_t current_ = ~0u; // the core whose code this thread runs; ~0: none
thread_local bool in_delivery_ = false;    // halt() has a delivery to unwind to
// halt() unwinds to the delivery that called the upcall (LLD-01.8 §6). Frames built without
// exceptions are unwound without running their destructors, as a longjmp would; the core holds
// nothing a dead machine needs released.
struct Halted : std::exception {};
constexpr std::size_t kGuard = 4096;

std::string fmt(const char* f, auto... a)
{
	char s[256];
	std::snprintf(s, sizeof s, f, a...);
	return s;
}
} // namespace

HostMachine* current_machine()
{
	return t_current;
}

std::uint32_t HostMachine::current_core() const
{
	return current_;
}

const char* run_result_name(RunResult r)
{
	switch (r) {
	case RunResult::done:
		return "done";
	case RunResult::quiescent:
		return "quiescent";
	case RunResult::step_limit:
		return "step_limit";
	case RunResult::panicked:
		return "panicked";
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
	while (ticks() < t) { // invert the drift; at most a step or two
		const std::uint64_t gap = t - ticks();
		true_ += std::max<std::uint64_t>(
		    1, std::uint64_t(__int128(gap) * 1'000'000 / (1'000'000 + drift_)));
	}
}

// ---- Building --------------------------------------------------------------------------------

HostMachine::HostMachine(Config c)
    : cfg_(std::move(c)), clock_(cfg_.timebase_hz), rec_(cfg_.record_capacity)
{
	if (cfg_.mode == Mode::checked) {
		throw std::runtime_error(
		    "Crucible-Host: the checked mode does not exist yet (build-order D-22)");
	}
	if (cfg_.cores == 0 || cfg_.cores > 64) {
		throw std::runtime_error("Crucible-Host: 1 to 64 cores");
	}
	off_t at = 0; // in ram_fd
	for (const Bank& b : cfg_.ram) {
		const std::size_t len = b.bytes + 2 * kGuard;
		void* p = mmap(nullptr, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
		if (p == MAP_FAILED) {
			throw std::runtime_error("Crucible-Host: mmap of RAM failed");
		}
		auto* host = static_cast<std::byte*>(p) + kGuard;
		if (cfg_.ram_fd >= 0) {
			if (mmap(host, b.bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, cfg_.ram_fd,
			         at) == MAP_FAILED) {
				throw std::runtime_error("Crucible-Host: mmap of the RAM file failed");
			}
			at += off_t(b.bytes);
		} else if (mprotect(host, b.bytes, PROT_READ | PROT_WRITE) != 0) {
			throw std::runtime_error("Crucible-Host: mprotect failed");
		}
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
	current_ = ~0u;
}

HostMachine::~HostMachine()
{
	for (RamBank& b : banks_) {
		munmap(b.host - kGuard, b.map_len);
	}
	if (t_current == this) {
		t_current = nullptr;
	}
}

kaos::boot::ParseResult HostMachine::boot()
{
	if (cfg_.dtb_file.empty()) {
		dtb_ = kaos::test::write_fdt(cfg_);
	} else {
		std::ifstream in(cfg_.dtb_file, std::ios::binary);
		if (!in) {
			throw std::runtime_error("Crucible-Host: cannot read " + cfg_.dtb_file);
		}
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
	if (on) {
		c_.features |= 1u << unsigned(f);
	} else {
		c_.features &= ~(1u << unsigned(f));
	}
	return *this;
}

MachineBuilder MachineBuilder::qemu_virt()
{
	return MachineBuilder{};
}

MachineBuilder MachineBuilder::k1()
{
	MachineBuilder b;
	b.cores(8)
	    .ram(0, 256ull << 20)
	    .ram_bank(0x1'0000'0000, 256ull << 20)
	    .reserved(0, 0x80000)
	    .timebase(24'000'000)
	    .intc(Intc::plic, 186)
	    .console_uart(0xd401'7000, 2);
	return b;
}

MachineBuilder MachineBuilder::k3()
{
	MachineBuilder b;
	b.cores(8)
	    .ram(0x1'0000'0000, 256ull << 20)
	    .timebase(24'000'000)
	    .intc(Intc::aia, 512)
	    .console_uart(0xd401'7000, 2);
	return b;
}

// ---- Physical memory -------------------------------------------------------------------------

std::byte* HostMachine::phys(PhysAddr pa, std::uint64_t n)
{
	for (auto [b, len] : windows_) {
		if (pa < b + len && pa + n > b) {
			fail(fmt("physical access to device window at %#llx", (unsigned long long)pa));
			return nullptr;
		}
	}
	for (RamBank& b : banks_) {
		if (pa >= b.base && n <= b.bytes && pa - b.base <= b.bytes - n) {
			return b.host + (pa - b.base);
		}
	}
	fail(fmt("out-of-range physical access %#llx", (unsigned long long)pa));
	return nullptr;
}

std::optional<PhysAddr> HostMachine::phys_of(const void* p) const
{
	const auto* c = static_cast<const std::byte*>(p);
	for (const RamBank& b : banks_) {
		if (c >= b.host && c < b.host + b.bytes) {
			return b.base + PhysAddr(c - b.host);
		}
	}
	return std::nullopt;
}

bool HostMachine::read_phys64(PhysAddr pa, std::uint64_t& v) const
{
	for (const RamBank& b : banks_) {
		if (pa >= b.base && pa + 8 <= b.base + b.bytes) {
			const std::byte* p = b.host + (pa - b.base);
			if ((pa & 7) == 0) { // a PTE: the kernel may be storing it on another core
				v = __atomic_load_n(reinterpret_cast<const std::uint64_t*>(p), __ATOMIC_ACQUIRE);
			} else {
				std::memcpy(&v, p, 8);
			}
			return true;
		}
	}
	return false;
}

PteReader HostMachine::reader() const
{
	return [this](PhysAddr pa, std::uint64_t& v) { return read_phys64(pa, v); };
}

void HostMachine::fail(std::string s)
{
	const Guard g(*this);
	if (std::find(failures_.begin(), failures_.end(), s) == failures_.end()) {
		failures_.push_back(std::move(s));
	}
}

// ---- The driver ------------------------------------------------------------------------------

bool HostMachine::deliverable(std::uint32_t c) const
{
	const Guard g(*this);
	const HostCore& k = cores_[c];
	if (!k.started) {
		return false;
	}
	for (const HostCore::PendingIpi& p : k.ipis) {
		if (p.due_step <= steps_) {
			return true;
		}
	}
	const std::uint64_t late = faults_.late_timers ? 1 : 0;
	if (k.timer_compare != ~0ull && k.timer_compare + late <= time_now()) {
		return true;
	}
	return intc_.deliverable(c) || (c == 0 && faults_.spurious_interrupt_line);
}

bool HostMachine::user_ready(std::uint32_t c) const
{
	const Guard g(*this);
	const HostCore& k = cores_[c];
	if (!k.started || k.user == nullptr) {
		return false;
	}
	const auto it = bound_.find(k.user);
	return it != bound_.end() && !it->second.over;
}

// Runs the kernel on core `c`: from here until `f` returns, the core is in it.
void HostMachine::kernel_entry(std::uint32_t c, const std::function<void()>& f)
{
	HostCore& k = cores_[c];
	current_ = c;
	{
		const Guard g(*this);
		k.idle = false;
		k.in_kernel = true;
		k.user = nullptr;
	}
	f();
	const Guard g(*this);
	k.in_kernel = false;
	if (enter_ && !k.idle && k.user == nullptr) {
		fail(fmt("core %u left the kernel with no thread, and is not idle", c));
	}
	after_delivery(c);
}

void HostMachine::deliver(std::uint32_t c)
{
	HostCore& k = cores_[c];
	Delivery d{Cause::interrupt, 0};
	rv64::Frame* user;
	{
		const Guard g(*this);
		auto ipi = std::find_if(k.ipis.begin(), k.ipis.end(),
		                        [&](const auto& p) { return p.due_step <= steps_; });
		const std::uint64_t late = faults_.late_timers ? 1 : 0;
		if (ipi != k.ipis.end()) {
			d = {Cause::ipi, std::uint32_t(ipi->kind)};
			k.ipis.erase(ipi);
			rec_.add(c, Kind::ipi_take, d.source);
		} else if (k.timer_compare != ~0ull && k.timer_compare + late <= time_now()) {
			d = {Cause::timer, 0};
			rec_.add(c, Kind::timer_fire, k.timer_compare, time_now());
			k.timer_compare = ~0ull; // delivered once; the kernel arms the next
		}
		rec_.add(c, Kind::deliver, std::uint64_t(d.cause), d.source);
		user = k.user;
	}
	if (enter_) {
		constexpr std::uint64_t kCode[] = {1, 1, 5, 9}; // by host::Cause
		const std::uint64_t scause = rv64::SCAUSE_INTERRUPT | kCode[unsigned(d.cause)];
		const rv64::Cause cause = rv64::decode(scause, d.source, user ? user->pc : 0);
		if (user) {
			user->scause = scause;
			user->stval = 0;
			user->flags = 0;
		}
		kernel_entry(c, [&] {
			if (user) {
				enter_(c, cause, *user);
			} else {
				wake_(c, cause);
			}
		});
		return;
	}
	if (!upcall_) {
		fail("an event was delivered with no upcall set");
		return;
	}
	kernel_entry(c, [&] { upcall_(c, d); });
}

// A word of the program's, which the kernel or another core may be at too: whole, if it is aligned.
static void user_word(std::byte* p, std::uint64_t& v, std::uint64_t size, bool write)
{
	const bool whole = reinterpret_cast<std::uintptr_t>(p) % size == 0;
	if (whole && size == 4) {
		auto* w = reinterpret_cast<std::uint32_t*>(p);
		write ? __atomic_store_n(w, std::uint32_t(v), __ATOMIC_RELAXED)
		      : void(v = __atomic_load_n(w, __ATOMIC_RELAXED));
	} else if (whole && size == 8) {
		auto* w = reinterpret_cast<std::uint64_t*>(p);
		write ? __atomic_store_n(w, v, __ATOMIC_RELAXED)
		      : void(v = __atomic_load_n(w, __ATOMIC_RELAXED));
	} else {
		std::memcpy(write ? static_cast<void*>(p) : &v, write ? static_cast<const void*>(&v) : p,
		            size);
	}
}

// The thread's next step, and the trap it takes, if any (§4.5).
void HostMachine::user_step(std::uint32_t c)
{
	rv64::Frame* f;
	std::uint64_t scause, stval = 0;
	{
		const Guard g(*this);
		current_ = c;
		f = cores_[c].user;
		Script& s = bound_.at(f);
		clock_.advance(user_step_ns_);
		UserStep step;
		if (const std::optional<UserStep> again = std::exchange(s.retry, std::nullopt)) {
			step = *again;
		} else if (s.call && f->pc == s.call_pc) { // rewound; an interrupt since cleared the flag
			step = *s.call;
		} else {
			rv64::Frame seen = *f;
			if (const std::optional<std::uint64_t> v = std::exchange(s.loaded, std::nullopt)) {
				seen.x[rv64::reg(10)] = *v;
			}
			step = s.thread->next(seen);
		}
		if (step.dirty_fp) {
			f->sstatus |= std::uint64_t{SSTATUS_FS_MASK};
		}
		if (step.dirty_vec) {
			f->sstatus |= std::uint64_t{SSTATUS_VS_MASK};
		}
		switch (step.action) {
		case UserAction::syscall:
			f->x[rv64::reg(17)] = step.args[0];
			for (unsigned i = 0; i < 6; i++) {
				f->x[rv64::reg(10 + i)] = step.args[1 + i];
			}
			s.call = step;
			s.call_pc = f->pc;
			f->pc += ECALL_LEN;
			scause = SCAUSE_ECALL_U;
			break;
		case UserAction::load:
		case UserAction::store: {
			const bool write = step.action == UserAction::store;
			const std::uint64_t va = step.args[0], size = step.args[write ? 2 : 1];
			const auto pa = translate(c, va, write, false, true);
			std::byte* p = pa ? phys(*pa, size) : nullptr;
			if (p == nullptr) {
				s.retry = step;
				scause = write ? 15 : 13;
				stval = va;
				break;
			}
			std::uint64_t v = write ? step.args[1] : 0;
			user_word(p, v, size, write);
			if (!write) {
				s.loaded = v;
			}
			return;
		}
		case UserAction::exec_fault:
			scause = 12;
			stval = step.args[0];
			break;
		case UserAction::compute:
			return;
		case UserAction::exit_test:
		default:
			s.over = true;
			return;
		}
		f->scause = scause;
		f->stval = stval;
		f->flags = scause == SCAUSE_ECALL_U ? FLAG_SYSCALL : 0;
		rec_.add(c, Kind::deliver, 4 /* a trap */, scause);
	}
	kernel_entry(c, [&] { enter_(c, rv64::decode(scause, stval, f->pc), *f); });
}

void HostMachine::after_delivery(std::uint32_t c)
{
	if (cores_[c].idle && queue_length_) {
		if (std::uint32_t n = queue_length_(c); n > 0) {
			fail(fmt("lost wakeup: core %u idled with %u runnable thread(s)", c, n));
		}
	}
	if (port_) {
		return;
	}
	for (std::string& s : check_tlb()) {
		fail(std::move(s));
	}
}

// A program's turn on the core (LLD-12.2 §4.3).
void HostMachine::port_step(std::uint32_t c, rv64::Frame& f)
{
	const std::optional<UserPort::Trap> t = port_->run(c, f);
	if (!t) {
		return;
	}
	f.scause = t->scause;
	f.stval = t->stval;
	f.flags = t->scause == SCAUSE_ECALL_U ? FLAG_SYSCALL : 0;
	kernel_entry(c, [&] { enter_(c, rv64::decode(t->scause, t->stval, f.pc), f); });
}

void HostMachine::run_core(std::uint32_t c, const std::function<bool()>& stop)
{
	t_current = this;
	current_ = c;
	in_delivery_ = true;
	try {
		while (!stop()) {
			if (deliverable(c)) {
				deliver(c);
			} else if (cores_[c].user != nullptr) {
				port_step(c, *cores_[c].user);
			} else {
				port_->idle(c);
			}
		}
	} catch (const Halted&) {
		cores_[c].in_kernel = false;
	}
	in_delivery_ = false;
	t_current = nullptr;
	current_ = ~0u;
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
	for (std::string& s : check_tlb()) {
		fail(std::move(s));
	}
	for (std::uint32_t c = 0; c < cores_.size(); c++) {
		if (cores_[c].idle && queue_length_) {
			if (std::uint32_t n = queue_length_(c); n > 0) {
				fail(fmt("lost wakeup: core %u idled with %u runnable thread(s)", c, n));
			}
		}
	}
}

bool HostMachine::deliver_one(std::uint32_t core)
{
	if (core >= cores_.size() || (!deliverable(core) && !user_ready(core))) {
		return false;
	}
	{
		const Guard g(*this);
		steps_++;
	}
	in_delivery_ = true;
	try {
		if (deliverable(core)) {
			deliver(core);
		} else {
			user_step(core);
		}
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
		if (n++ >= max_steps) {
			return RunResult::step_limit;
		}
		std::vector<std::uint32_t> cand;
		for (std::uint32_t c = 0; c < cores_.size(); c++) {
			if (deliverable(c)) {
				cand.push_back(c);
			}
		}
		if (cand.empty()) { // no event: the cores' user threads, in turn
			const auto n_cores = std::uint32_t(cores_.size());
			for (std::uint32_t i = 1; i <= n_cores; i++) {
				const std::uint32_t c = (last_user_ + i) % n_cores;
				if (user_ready(c)) {
					cand.push_back(c);
				}
			}
			if (!cand.empty() && !cfg_.shuffle) {
				last_user_ = cand.front();
			}
		}
		if (cand.empty()) {
			// Nothing to do now: move time to the earliest armed timer, else stop.
			std::uint64_t t = ~0ull;
			for (const HostCore& k : cores_) {
				if (k.started && k.timer_compare != ~0ull) {
					t = std::min(t, k.timer_compare);
				}
			}
			bool ipi_later = false;
			for (const HostCore& k : cores_) {
				ipi_later = ipi_later || !k.ipis.empty();
			}
			if (ipi_later) { // delayed IPIs: the driver's steps are their clock
				steps_++;
				continue;
			}
			if (t == ~0ull) {
				return done() ? RunResult::done : RunResult::quiescent;
			}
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

bool HostMachine::run_threaded(const std::function<bool()>& done, std::uint64_t limit)
{
	std::vector<std::thread> threads;
	std::atomic<bool> ok = true, stop = false;
	for (std::uint32_t c = 0; c < cores_.size(); c++) {
		if (!cores_[c].started) {
			continue;
		}
		threads.emplace_back([&, c] {
			t_current = this;
			current_ = c;
			for (std::uint64_t n = 0; !stop.load(std::memory_order_acquire); n++) {
				if (done()) {
					break;
				}
				bool busy;
				{
					const Guard g(*this);
					if (n >= limit || panicked_) {
						ok.store(false, std::memory_order_relaxed);
						stop.store(true, std::memory_order_release);
						break;
					}
					busy = deliverable(c) || user_ready(c);
				}
				if (busy) {
					deliver_one(c);
				} else { // wfi: the shared clock must still move for a timer to come
					{
						const Guard g(*this);
						clock_.advance(user_step_ns_);
					}
					std::this_thread::yield();
				}
			}
			t_current = nullptr;
			current_ = ~0u;
		});
	}
	for (std::thread& t : threads) {
		t.join();
	}
	return ok.load(std::memory_order_relaxed);
}

RunResult HostMachine::run_until_quiescent(std::uint64_t max_steps)
{
	const RunResult r = run_until([] { return false; }, max_steps);
	return r == RunResult::done ? RunResult::quiescent : r;
}

// ---- Checks ----------------------------------------------------------------------------------

std::vector<std::string> HostMachine::check_tlb() const
{
	const Guard g(*this);
	std::vector<std::string> out;
	constexpr std::uint64_t perms = PTE_R | PTE_W | PTE_X | PTE_U;
	for (const HostCore& k : cores_) {
		for (const TlbEntry& e : k.tlb.entries) {
			// T4: an entry under the number this core now runs, filled from another space: the
			// number was given again without the old generation's entries flushed.
			if (!e.global && k.root != 0 && e.asid == k.asid && e.root != k.root) {
				out.push_back(
				    fmt("asid %u reused with old-generation entries on core %u (va %#llx)", e.asid,
					    k.id, (unsigned long long)e.page));
			}
			// T5: a global entry the kernel tables no longer allow: a kernel mapping changed and no
			// global flush reached this core.
			if (e.global) {
				const Walk w =
				    walk(reader(), cfg_.paging, kernel_root_ ? kernel_root_ : e.root, e.page);
				if (!w.ok || pte_pa(w.pte) != pte_pa(e.pte) || (e.pte & perms & ~w.pte) != 0) {
					out.push_back(
					    fmt("kernel mapping changed without a global flush: core %u va %#llx", k.id,
						    (unsigned long long)e.page));
				}
			}
		}
	}
	if (freed_.empty()) {
		return out;
	}
	for (const HostCore& k : cores_) {
		for (const TlbEntry& e : k.tlb.entries) { // T1
			if (e.global) {
				continue; // the direct map covers every frame, freed or not; T5 covers kernel
				          // entries
			}
			const std::uint64_t first = pte_pa(e.pte) >> 12, n = leaf_bytes(e.level) >> 12;
			auto it = freed_.lower_bound(first);
			if (it != freed_.end() && it->first < first + n) {
				out.push_back(fmt(
				    "stale translation: core %u asid %u va %#llx -> pfn %#llx (freed at seq %llu)",
				    k.id, e.asid, (unsigned long long)e.page + ((it->first - first) << 12),
				    (unsigned long long)it->first, (unsigned long long)it->second));
			}
		}
		for (const Tlb::NonLeaf& t : k.tlb.cached_nonleaf) { // T3
			if (freed_.count(t.table >> 12)) {
				out.push_back(fmt("freed table frame %#llx still cached by core %u",
				                  (unsigned long long)(t.table >> 12), k.id));
			}
		}
	}
	return out;
}

std::vector<std::string> HostMachine::check_unmapped(std::uint16_t asid, VirtAddr va,
                                                     std::uint64_t len) const
{
	// T2: no core may hold an entry for the range wider than what the tables now allow.
	std::vector<std::string> out;
	constexpr std::uint64_t perms = PTE_R | PTE_W | PTE_X | PTE_U;
	for (const HostCore& k : cores_) {
		for (const TlbEntry& e : k.tlb.entries) {
			if (e.global || e.asid != asid) {
				continue;
			}
			if (e.page >= va + len || e.page + leaf_bytes(e.level) <= va) {
				continue;
			}
			const Walk w = walk(reader(), cfg_.paging, e.root, e.page);
			const bool wider =
			    !w.ok || pte_pa(w.pte) != pte_pa(e.pte) || (e.pte & perms & ~w.pte) != 0;
			if (wider) {
				out.push_back(fmt("stale entry after unmap/protect: core %u asid %u va %#llx", k.id,
				                  asid, (unsigned long long)e.page));
			}
		}
	}
	return out;
}

std::string HostMachine::report() const
{
	std::string s;
	for (const std::string& f : failures_) {
		s += "  " + f + "\n";
	}
	s += fmt("  seed %llu, %llu records (%llu dropped); the last 200:\n",
	         (unsigned long long)cfg_.seed, (unsigned long long)rec_.mark(),
	         (unsigned long long)rec_.dropped());
	return s + rec_.dump_last(200);
}

// ---- The Crucible side -----------------------------------------------------------------------

void HostMachine::timer_arm(std::uint64_t ticks)
{
	const Guard g(*this);
	HostCore& k = cores_.at(current_);
	k.timer_compare = ticks;
	if (cfg_.has(Feature::sstc)) {
		rec_.add(current_, Kind::timer_arm, ticks);
	} else {
		rec_.add(current_, Kind::sbi_call, 0x54494D45 /* TIME */, 0, ticks);
	}
}

void HostMachine::switch_space(PhysAddr root, std::uint16_t asid)
{
	const Guard g(*this);
	HostCore& k = cores_.at(current_);
	k.root = root;
	k.asid = asid;
	rec_.add(current_, Kind::satp_write, root, asid);
	if (port_) {
		port_->space(root, asid);
	}
}

void HostMachine::sfence(std::optional<std::uint16_t> asid, const VirtAddr* va, std::uint32_t n)
{
	if (port_) { // without the machine's lock: it waits for the program's process
		port_->flush(asid, va, n);
		return;
	}
	if (n == 0) {
		sfence(asid, std::nullopt);
	}
	for (std::uint32_t i = 0; i < n; i++) {
		sfence(asid, va[i]);
	}
}

void HostMachine::sfence(std::optional<std::uint16_t> asid, std::optional<VirtAddr> va)
{
	if (port_) {
		port_->flush(asid, va ? &*va : nullptr, va ? 1 : 0);
		return;
	}
	const Guard g(*this);
	cores_.at(current_).tlb.flush(asid, va);
	rec_.add(current_, va || asid ? Kind::sfence : Kind::sfence_all, asid.value_or(0xFFFF),
	         va.value_or(~0ull));
}

void HostMachine::send_ipi(std::uint64_t mask, Ipi kind)
{
	const Guard g(*this);
	for (std::uint32_t c = 0; c < cores_.size(); c++) {
		if (!(mask >> c & 1)) {
			continue;
		}
		rec_.add(current_, cfg_.intc == Intc::aia ? Kind::ipi_send : Kind::sbi_call, c,
		         std::uint64_t(kind));
		if (kind == Ipi::shootdown && faults_.drop_shootdowns) {
			rec_.add(current_, Kind::fault_injected, 1 /* drop_shootdowns */, c);
			continue;
		}
		cores_[c].ipis.push_back({kind, steps_ + faults_.ipi_delay_steps});
		if (port_) {
			port_->kick(c);
		}
	}
}

void HostMachine::line_mask(std::uint32_t line)
{
	const Guard g(*this);
	intc_.mask(line);
	rec_.add(current_, Kind::line_mask, line);
}

void HostMachine::wire(std::uint32_t line, bool up, bool level)
{
	const Guard g(*this);
	if (up) {
		intc_.raise_wired(line, level);
	} else {
		intc_.lower_wired(line);
	}
	for (std::uint32_t c = 0; port_ && c < cores_.size(); c++) {
		port_->kick(c);
	}
}

void HostMachine::line_unmask(std::uint32_t line)
{
	const Guard g(*this);
	intc_.unmask(line);
	rec_.add(current_, Kind::line_unmask, line);
	for (std::uint32_t c = 0; port_ && c < cores_.size(); c++) {
		if (c != current_ && intc_.deliverable(c)) {
			port_->kick(c); // it was up already, and is another core's
		}
	}
}

void HostMachine::line_route(std::uint32_t line, std::uint32_t core)
{
	const Guard g(*this);
	intc_.route(line, core);
}

std::optional<std::uint32_t> HostMachine::claim()
{
	const Guard g(*this);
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
	const Guard g(*this);
	intc_.complete(current_, line);
	rec_.add(current_, Kind::line_complete, line);
}

void HostMachine::idle()
{
	const Guard g(*this);
	cores_.at(current_).idle = true;
	rec_.add(current_, Kind::idle);
}

void HostMachine::console_write(std::string_view s)
{
	const Guard g(*this);
	console_ += s;
	rec_.add(current_, Kind::console, s.size());
	// NOLINTNEXTLINE(concurrency-mt-unsafe): read on the test's own thread, nothing sets it
	if (std::getenv("KAOS_HOST_VERBOSE")) {
		std::fwrite(s.data(), 1, s.size(), stderr);
	}
}

void HostMachine::halt(std::string_view reason)
{
	{
		const Guard g(*this);
		panicked_ = true;
		panic_message_ = reason;
		rec_.add(current_, Kind::panic);
	}
	if (in_delivery_) {
		throw Halted{};
	}
	std::fprintf(stderr, "Crucible-Host: halt outside a delivery: %.*s\n", int(reason.size()),
	             reason.data());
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
	entry(core); // sequential mode: the secondary entry runs now, on its core
	k.in_kernel = false;
	current_ = caller;
	return true;
}

void HostMachine::note_frame_free(std::uint64_t pfn)
{
	if (port_) {
		return;
	}
	const Guard g(*this);
	const std::byte* page = phys(pfn << 12, 4096);
	std::erase_if(bound_, [&](const auto& b) { // a thread ended: its script with it
		const auto* at = reinterpret_cast<const std::byte*>(b.first);
		return at >= page && at < page + 4096;
	});
	freed_[pfn] = rec_.add(current_, Kind::frame_free, pfn);
}

void HostMachine::note_frame_alloc(std::uint64_t pfn)
{
	if (port_) {
		return;
	}
	const Guard g(*this);
	freed_.erase(pfn);
	rec_.add(current_, Kind::frame_alloc, pfn);
}

void HostMachine::cache_event(Kind k, std::uintptr_t addr, std::uint64_t len)
{
	const Guard g(*this);
	const std::optional<PhysAddr> pa = phys_of(reinterpret_cast<const void*>(addr));
	rec_.add(current_, k, pa.value_or(addr), len, pa ? 1 : 0);
}

void HostMachine::cache_range(Kind k, const void* p, std::uint64_t len)
{
	const Guard g(*this);
	const std::optional<PhysAddr> pa = phys_of(p);
	if (!pa) {
		return;
	}
	switch (k) {
	case Kind::cbo_clean:
		dma_.cbo_clean(*pa, len);
		break;
	case Kind::cbo_flush:
		dma_.cbo_flush(*pa, len);
		break;
	case Kind::cbo_inval:
		dma_.cbo_inval(*pa, len);
		break;
	case Kind::cbo_zero:
		dma_.cpu_write(*pa, len);
		break;
	default:
		break;
	}
}

std::optional<PhysAddr> HostMachine::translate(std::uint32_t core, VirtAddr va, bool write,
                                               bool exec, bool user)
{
	const Guard g(*this);
	HostCore& k = cores_.at(core);
	std::uint64_t pte;
	PhysAddr pa;
	if (port_) {
		const Walk w = walk_tables(k.root, va);
		if (!w.ok) {
			return std::nullopt;
		}
		pte = w.pte;
		pa = w.pa;
	} else if (const TlbEntry* e = k.tlb.lookup(k.asid, va)) {
		pte = e->pte;
		pa = pte_pa(e->pte) | (va - e->page);
	} else {
		const Walk w = walk(reader(), cfg_.paging, k.root, va);
		if (!w.ok) {
			return std::nullopt;
		}
		for (std::uint8_t i = 0; i < w.ntables; i++) {
			k.tlb.cached_nonleaf.push_back({k.asid, w.tables[i]});
		}
		k.tlb.insert({k.asid, bool(w.pte & PTE_G), va & ~(leaf_bytes(w.level) - 1), w.level, w.pte,
		              k.root, rec_.mark()});
		pte = w.pte;
		pa = w.pa;
	}
	if ((write && !(pte & PTE_W)) || (exec && !(pte & PTE_X)) ||
	    (!write && !exec && !(pte & PTE_R)) || (user != bool(pte & PTE_U))) {
		return std::nullopt;
	}
	return pa;
}

void HostMachine::resume_user(std::uint32_t core)
{
	const Guard g(*this);
	HostCore& k = cores_.at(core);
	if (port_ || !cfg_.tlb_prefetch || k.root == 0) {
		return;
	}
	const std::uint64_t seq = rec_.mark();
	for_each_leaf(reader(), cfg_.paging, k.root, [&](VirtAddr va, const Walk& w) {
		for (std::uint8_t i = 0; i < w.ntables; i++) {
			k.tlb.cached_nonleaf.push_back({k.asid, w.tables[i]});
		}
		k.tlb.insert({k.asid, bool(w.pte & PTE_G), va, w.level, w.pte, k.root, seq});
	});
}

void HostMachine::resume_user(std::uint32_t core, rv64::Frame& f)
{
	const Guard g(*this);
	resume_user(core);
	cores_.at(core).user = &f;
	if (port_) {
		return;
	}
	if (bound_.contains(&f)) { // else its first resume, as its frame was not freed since
		return;
	}
	if (const auto it = scripts_.find(f.pc); it != scripts_.end() && !it->second.empty()) {
		bound_[&f] = Script{std::move(it->second.front()), {}, {}, false};
		it->second.pop_front();
	} else {
		fail(
		    fmt("a thread was resumed at pc %#llx, which has no script", (unsigned long long)f.pc));
	}
}

std::optional<VirtAddr> HostMachine::user_copy(std::byte* k, VirtAddr u, std::uint64_t n,
                                               bool to_user)
{
	const Guard g(*this);
	while (n > 0) {
		const std::uint64_t in_page = std::min<std::uint64_t>(n, 4096 - (u & 4095));
		if (const std::optional<VirtAddr> at = faults_.user_copy_fault_at;
		    at && *at >= u && *at < u + in_page) {
			rec_.add(current_, Kind::fault_injected, 4 /* user copy */, *at);
			faults_.user_copy_fault_at.reset();
			return at;
		}
		const auto pa = translate(current_, u, to_user, false, true);
		std::byte* p = pa ? phys(*pa, in_page) : nullptr;
		if (p == nullptr) {
			return u;
		}
		std::memcpy(to_user ? p : k, to_user ? k : p, in_page);
		k += in_page;
		u += in_page;
		n -= in_page;
	}
	return std::nullopt;
}

std::optional<VirtAddr> HostMachine::user_copy_from(void* dst, VirtAddr src, std::uint64_t n)
{
	return user_copy(static_cast<std::byte*>(dst), src, n, false);
}

std::optional<VirtAddr> HostMachine::user_copy_to(VirtAddr dst, const void* src, std::uint64_t n)
{
	return user_copy(static_cast<std::byte*>(const_cast<void*>(src)), dst, n, true);
}

} // namespace kaos::crucible::host
