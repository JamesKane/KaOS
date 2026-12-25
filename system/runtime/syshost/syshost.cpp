// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's process of libsys-host (LLD-12.2 §4): the port that runs a KaOS thread in a slot of
// its program's process, the fills and flushes of that process's window, and its start and end.
#include "rt.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <crucible/host/kernel.hpp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <debug/log_ring.hpp>
#include <facts/report.hpp>
#include <fcntl.h>
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/ring.h>
#include <kaos/abi/syscall.h>
#include <kaos/abi/version.h>
#include <kaos/bootfs/bootfs.hpp>
#include <kaos/bootfs/elf.hpp>
#include <kaos/startup.h>
#include <kaos/syshost/syshost.hpp>
#include <linux/futex.h>
#include <mutex>
#include <poll.h>
#include <random>
#include <shared_mutex>
#include <spawn.h>
#include <support_words.hpp>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <writer.hpp>

extern char** environ; // NOLINT(readability-redundant-declaration)
// NOLINTBEGIN(bugprone-reserved-identifier): TSan's names
extern "C" void __tsan_acquire(void*) __attribute__((weak));
extern "C" void __tsan_release(void*) __attribute__((weak));
// NOLINTEND(bugprone-reserved-identifier)

namespace kaos::hosttest {

namespace {

using namespace syshost;
using crucible::Frame;
using crucible::rv64::reg;
using P = HostKernel::P;
using Vm = HostKernel::Vm;
using Threads = HostKernel::Threads;
using Sched = HostKernel::Sched;
using FrameWorld = HostKernel::FrameWorld;
using core::object::DomainSlot;
using core::sched::ThreadSlot;
using core::vm::ObjRef;
using Trap = host::UserPort::Trap;
using std::int64_t;

constexpr uint32_t kPreemptStep = 40;            // ticks that found the thread in host code
constexpr uint64_t kPreemptPark = 2'000'000'000; // it is stuck in the host
constexpr uint64_t kPreemptRetry = 50'000, kFinishLimit = 2'000'000'000;
constexpr uint64_t kFillAround = 16;
constexpr uint32_t kObjects = 16384; // of each kind
constexpr uint64_t kStackPages = KAOS_INIT_STACK_SIZE / kPageBytes;
constexpr uint32_t kReadWrite = uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;
constexpr uint32_t kDomainRights = uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_KILL;
constexpr uint32_t kThreadRights = uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_START;
constexpr uint32_t kContextRights =
    uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_BIND | KAOS_RIGHT_CONFIGURE;
constexpr uint32_t kReadRights =
    uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_MAP_READ;
constexpr uint32_t kFirstAuthorities =
    uint32_t{KAOS_AUTH_LOG} | KAOS_AUTH_HARDWARE | KAOS_AUTH_MINT_EXEC | KAOS_AUTH_REALTIME;
constexpr uint64_t kNoTimer = uint64_t{1} << 56; // ticks: the kernel's "never" is above it
constexpr int kHostReadWrite = int(uint32_t{PROT_READ} | PROT_WRITE);
constexpr uint32_t kFetchFault = 12, kLoadFault = 13, kStoreFault = 15;

uint64_t host_now()
{
	timespec t{};
	(void)clock_gettime(CLOCK_MONOTONIC, &t);
	return uint64_t(t.tv_sec) * 1'000'000'000 + uint64_t(t.tv_nsec);
}
timespec to_timespec(uint64_t ns)
{
	return {time_t(ns / 1'000'000'000), long(ns % 1'000'000'000)};
}

// ---- Futexes ------------------------------------------------------------------------------

struct Word {
	const void* at;
	uint32_t seen;
	bool shared;
};
// Until one of the words moves, or CLOCK_MONOTONIC reaches `until` (~0: never).
template <size_t N> void wait_any(const Word (&words)[N], uint64_t until = ~uint64_t{0})
{
	futex_waitv v[N]{};
	for (size_t i = 0; i < N; i++) {
		v[i].val = words[i].seen;
		v[i].uaddr = reinterpret_cast<uint64_t>(words[i].at);
		v[i].flags = words[i].shared ? uint32_t{FUTEX_32} : uint32_t{FUTEX_32} | FUTEX_PRIVATE_FLAG;
	}
	const timespec t = to_timespec(until);
	(void)syscall(SYS_futex_waitv, v, N, 0, until == ~uint64_t{0} ? nullptr : &t, CLOCK_MONOTONIC);
}
void wake(const void* word, bool shared)
{
	(void)syscall(SYS_futex, word, shared ? FUTEX_WAKE : FUTEX_WAKE_PRIVATE, 0x7FFFFFFF, nullptr,
	              nullptr, 0);
}
// The device's side: the program does not synchronise with it by anything a sanitizer sees.
[[clang::disable_sanitizer_instrumentation]] void raw_copy(void* to, const void* from, size_t n)
{
	auto* const t = static_cast<volatile std::byte*>(to);
	const auto* const f = static_cast<const volatile std::byte*>(from);
	for (size_t i = 0; i < n;) { // a word of a ring is written at once
		if ((reinterpret_cast<uint64_t>(t + i) | reinterpret_cast<uint64_t>(f + i)) % 8 == 0 &&
		    n - i >= 8) {
			*reinterpret_cast<volatile uint64_t*>(t + i) =
			    *reinterpret_cast<const volatile uint64_t*>(f + i);
			i += 8;
		} else if ((reinterpret_cast<uint64_t>(t + i) | reinterpret_cast<uint64_t>(f + i)) % 2 ==
		               0 &&
		           n - i >= 2) {
			*reinterpret_cast<volatile uint16_t*>(t + i) =
			    *reinterpret_cast<const volatile uint16_t*>(f + i);
			i += 2;
		} else {
			t[i] = f[i];
			i++;
		}
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
}
template <class T> T look(const T& word)
{
	static_assert(sizeof(T) == 4);
	return T(__atomic_load_n(reinterpret_cast<const uint32_t*>(&word), __ATOMIC_ACQUIRE));
}
template <class T> void put(T& word, T v)
{
	static_assert(sizeof(T) == 4);
	__atomic_store_n(reinterpret_cast<uint32_t*>(&word), uint32_t(v), __ATOMIC_RELEASE);
}

std::string error_text(int e)
{
	return std::error_code(e, std::generic_category()).message();
}
std::string signal_text(int n)
{
	const char* const s = sigdescr_np(n);
	return s != nullptr ? s : std::to_string(n);
}
int high(int fd) // out of the way of the descriptors a program's process has
{
	const int up = fcntl(fd, F_DUPFD_CLOEXEC, 100);
	::close(fd);
	return up;
}

// ---- A domain's process, and a KaOS thread's slot in it ---------------------------------------

struct Proc {
	Proc() = default;
	Proc(const Proc&) = delete;
	Proc& operator=(const Proc&) = delete;
	~Proc()
	{
		for (const int fd : {pidfd, err, area_fd}) {
			if (fd >= 0) {
				::close(fd);
			}
		}
		if (area != nullptr) {
			munmap(area, sizeof(Area));
		}
	}
	bool dead() const { return look(area->header.dead) != 0; }

	std::string name;
	DomainSlot* d = nullptr;
	uint64_t koid = 0, gen = 0;
	bool self = false; // SysHost::enter's
	pid_t pid = 0;
	int pidfd = -1, err = -1, area_fd = -1;
	Area* area = nullptr;
	std::atomic<bool> expected = false; // its end
	std::atomic<bool> came = false;     // its first thread was in its slot
	std::atomic<bool> reported = false;

	std::mutex fill; // the window, and the agent
	std::unordered_set<uint64_t> filled;
	uint64_t root = 0;
	std::atomic<int> asid = -1;

	std::mutex slot_mu;
	uint32_t next_slot = 0;
	std::vector<uint32_t> leaving; // slots whose threads are on their way out

	std::mutex text_mu;
	std::string text; // stderr's end
};
struct Thread {
	std::shared_ptr<Proc> proc;
	Slot* s = nullptr;
	uint32_t slot = 0;
	bool running = false; // the slot is the program's
	Entry last = Entry::Gone;
	uint64_t number = 0;     // of its last call
	uint64_t pc = 0, sp = 0; // where it stopped
	uint64_t va = 0;         // its fault
	Access access = Access::Read;
	uint64_t koid = 0;
};

} // namespace

class SysHost::Impl final : public host::UserPort, public UserSide
{
  public:
	explicit Impl(Options o) : opt_(std::move(o)), began_(host_now())
	{
		if (opt_.cores == 0 || opt_.cores > 16) {
			die("1 to 16 cores");
		}
		ram_fd_ = high(memfd_create("kaos-ram", MFD_CLOEXEC));
		if (ram_fd_ < 0 || ftruncate(ram_fd_, off_t(opt_.ram)) != 0) {
			die("no memory for the RAM");
		}
		host::Config c = host::MachineBuilder::qemu_virt().config();
		c.cores = opt_.cores;
		c.ram = {{kRamBase, opt_.ram}};
		c.paging = host::Paging::sv48;
		c.mode = host::Mode::threaded;
		c.tlb_prefetch = false;
		c.record_capacity = 4096;
		c.ram_fd = ram_fd_;
		m_ = std::make_unique<host::HostMachine>(c);
		start_clock();
		m_->set_user_port(this);
		k_ = std::make_unique<HostKernel>(*m_, opt_.cores, kObjects);
		k_->keep_last_frame(); // the clock's
		k_->side = this;
		k_->svpbmt = opt_.svpbmt;
		k_->noncoherent = opt_.noncoherent;
		// The caches' blocks, for the kernel alone.
		crucible::cache::set_facts(
		    {.cbom_block = uint16_t(opt_.noncoherent != ~uint64_t{0} ? 64 : 0)});
		k_->on_call = [](uint32_t c, ThreadSlot& t, Frame& f) {
			HostKernel::Calls::dispatch(c, t, f);
		};
		k_->on_domain_empty = [this](DomainSlot& d) { domain_over(d); };
		prepare();
		k_->use_scheduler();
		k_->on_timer = [this](uint32_t core) {
			Sched::on_timer(core);
			if (core == 0) {
				count_memory();
			}
		};
		k_->on_kick = [this](uint32_t core) {
			run_jobs(core);
			Sched::on_kick(core);
		};
		for (uint32_t i = 0; i < opt_.cores; i++) {
			m_->on_core(i, [&] {
				if (Sched::reclaim_thread_create(i, k_->koids[i]) != obj::Status::ok) {
					die("no reclaim thread");
				}
			});
		}
		frames_ = k_->frames_out.load();
		k_->parallel = true;
		wake_fd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
		watcher_ = std::thread([this] { watch(); });
		for (uint32_t i = 0; i < opt_.cores; i++) {
			cores_.emplace_back([this, i] {
				m_->run_core(i, [this] { return stopping_.load(std::memory_order_acquire); });
				if (!stopping_.load()) {
					die("the kernel panicked: " + std::string(m_->panic_message()));
				}
			});
		}
	}
	Impl(const Impl&) = delete;
	Impl& operator=(const Impl&) = delete;
	// NOLINTNEXTLINE(bugprone-exception-escape): then the test is over
	~Impl() override
	{
		end_all();
		if (const std::string f = failures(); !f.empty()) {
			die(f);
		}
		stopping_ = true;
		for (uint32_t i = 0; i < opt_.cores; i++) {
			kick(i);
		}
		for (std::vector<std::thread>* all : {&cores_, &late_}) {
			for (std::thread& t : *all) {
				t.join();
			}
		}
		poke();
		watcher_.join();
		k_.reset();
		m_.reset();
		::close(wake_fd_);
		::close(ram_fd_);
	}

	// ---- UserPort: a core's own thread ---------------------------------------------------------

	std::optional<Trap> run(uint32_t core, Frame& f) override
	{
		std::shared_ptr<Thread> t = thread_of(f);
		if (t == nullptr) {
			if (const std::optional<Trap> trap = bind(core, f, t)) {
				return trap;
			}
		}
		Proc& p = *t->proc;
		note_space(core, t->proc);
		if (!t->running) {
			if (!arrived(core, *t)) {
				return std::nullopt;
			}
			if (t->last == Entry::Syscall && f.pc == t->pc - ECALL_LEN) { // a wait, begun again
				f.pc = t->pc;
				return Trap{SCAUSE_ECALL_U, 0};
			}
			if (opt_.chaos && !shaken_[core] && random(core) % 16 == 0) {
				shaken_[core] = true; // once a return
				slice_over(core);
				return std::nullopt;
			}
			shaken_[core] = false;
			if (opt_.chaos) {
				slice_[core] = host_now() + 50'000 + random(core) % 4'000'000;
			}
			resume(*t, f);
		}
		for (;;) {
			const uint32_t seen = kicks_[core].load(std::memory_order_acquire);
			const SlotState now = look(t->s->state);
			if (now == SlotState::Kernel) {
				t->running = false;
				if (p.self && __tsan_acquire != nullptr) {
					__tsan_acquire(t->s);
				}
				if (const auto out = stopped(*t, f)) {
					return *out;
				}
				continue;
			}
			const bool gone = p.dead() && !opt_.flaws.dead_ignored;
			if (opt_.chaos && host_now() >= slice_[core]) {
				slice_[core] = ~uint64_t{0};
				slice_over(core);
			}
			if (m_->event_due(core)) {
				if (gone || p.self) {
					return std::nullopt; // enter's goes on: it is the test's own code
				}
				preempt(*t);
				continue;
			}
			if (gone) {
				wait_any({{&kicks_[core], seen, false}}, until(core));
				continue;
			}
			wait_any({{&t->s->state, uint32_t(now), true}, {&kicks_[core], seen, false}},
			         until(core));
		}
	}

	void idle(uint32_t core) override
	{
		const uint32_t seen = kicks_[core].load(std::memory_order_acquire);
		{
			const std::scoped_lock l(idle_mu_);
			idle_ |= uint32_t{1} << core;
			if (opt_.clock == ClockMode::Warp && idle_ == (uint32_t{1} << opt_.cores) - 1) {
				jump();
			}
		}
		if (!m_->event_due(core) && !stopping_.load(std::memory_order_acquire)) {
			wait_any({{&kicks_[core], seen, false}}, timer(core));
		}
		const std::scoped_lock l(idle_mu_);
		idle_ &= ~(uint32_t{1} << core);
	}

	void kick(uint32_t core) override
	{
		if (const uint32_t me = World::core(); opt_.chaos && me != core) {
			std::this_thread::sleep_for(std::chrono::microseconds(random(me) % 100));
		}
		kicks_[core].fetch_add(1, std::memory_order_acq_rel);
		wake(&kicks_[core], false);
	}

	void space(host::PhysAddr, uint16_t) override {} // note_space looks

	void flush(std::optional<uint16_t> asid, const uint64_t* va, uint32_t n) override
	{
		if (!asid) {
			if (va != nullptr) {
				return; // of the kernel's own half
			}
			for (const std::shared_ptr<Proc>& p : processes()) {
				flush(*p, nullptr, 0);
			}
			return;
		}
		std::shared_ptr<Proc> p;
		{
			const std::shared_lock l(mu_);
			const auto at = spaces_.find(*asid);
			p = at != spaces_.end() ? at->second : nullptr;
		}
		if (p != nullptr) {
			flush(*p, va, n);
		}
	}

	uint64_t ticks() const override
	{
		const uint64_t warp = __atomic_load_n(&clock_->warp_ns, __ATOMIC_ACQUIRE);
		return opt_.clock == ClockMode::Manual ? warp / kTickNs
		                                       : (host_now() - clock_->start_ns + warp) / kTickNs;
	}

	// ---- UserSide ----------------------------------------------------------------------------

	uint64_t window_base() const override { return kWindowBase; }
	uint64_t window_end() const override { return kWindowEnd; }

	// §4.5. The process may be gone; then nothing is there.
	bool copy(DomainSlot& d, void* k, uint64_t va, uint64_t n, bool to_user) override
	{
		const std::shared_ptr<Proc> p = process_of(d);
		if (p == nullptr || (opt_.flaws.no_foreign_word && n == 4)) {
			return false;
		}
		iovec mine{k, n}, theirs{reinterpret_cast<void*>(va), n};
		// Raw: the kernel's own memory, whatever a sanitizer thinks of it. The counts and the flags
		// are longs, and syscall() widens nothing.
		const long r = syscall(to_user ? SYS_process_vm_writev : SYS_process_vm_readv, p->pid,
		                       &mine, 1UL, &theirs, 1UL, 0UL);
		if (r < 0 && errno == EPERM) {
			die("the host lets no process read its child's memory (kernel.yama.ptrace_scope)");
		}
		return r == long(n);
	}

	void thread_ended(ThreadSlot& t) override
	{
		std::shared_ptr<Thread> mine;
		const Frame* f = &Threads::saved(t).frame;
		{
			const std::unique_lock l(mu_);
			const auto at = threads_.find(f);
			if (at == threads_.end()) {
				return; // it never ran
			}
			mine = at->second;
			threads_.erase(at);
		}
		Slot& s = *mine->s;
		if (mine->last == Entry::Syscall && mine->number == KAOS_SYS_THREAD_EXIT) {
			{
				const std::scoped_lock l(mine->proc->slot_mu);
				mine->proc->leaving.push_back(mine->slot);
			}
			s.resume = Resume::Leave;
			hand(*mine);
			return;
		}
		if (!mine->running) {
			put(s.state, SlotState::Dead);
		}
	}

	void answered(uint64_t number, uint64_t op, uint64_t status) override
	{
		const std::scoped_lock l(log_mu_);
		statuses_.insert({number, op, status});
	}
	void wrote(std::string_view text) override
	{
		const std::scoped_lock l(log_mu_);
		log_ += text;
		logged_.notify_all();
		ring_.append(World::core(), P::now_ns(), text.data(), uint32_t(text.size()));
		if (opt_.echo) {
			(void)std::fwrite(text.data(), 1, text.size(), stdout);
			(void)std::fflush(stdout);
		}
	}

	// ---- What SysHost does -------------------------------------------------------------------

	Team start_first()
	{
		if (image_pages_ == 0) {
			die("no boot image: Options::bootfs");
		}
		bootfs::Bootfs fs;
		if (bootfs::Bootfs::open(image_.image, fs) != bootfs::BootfsError::Ok) {
			die("the boot image is wrong");
		}
		for (uint32_t i = 0; i < fs.count(); i++) {
			const bootfs::Entry e = fs.entry(i);
			if ((e.flags & KAOS_BOOTFS_INIT) != 0) {
				Team t;
				on_kernel([&] {
					t = make(true, image_ref_, e.data_offset / kPageBytes, fs.data(i), {}, nullptr);
				});
				return t;
			}
		}
		die("the boot image has no init");
	}
	Team start(std::string_view program, const StartSet& set)
	{
		std::vector<uint8_t> stub;
		const std::string path = std::string(KAOS_HOST_STUBS "/") + std::string(program);
		if (const std::string e = bootfs::read_file(path, stub); !e.empty()) {
			die(e);
		}
		stub.resize(bootfs::round_up_page(stub.size()));
		Team t;
		on_kernel([&] {
			const ObjRef file = memory_of_bytes(stub);
			t = make(false, file, 0, stub, set, nullptr);
			Vm::abandon(file);
		});
		return t;
	}
	void kill(Team t)
	{
		on_kernel([&] {
			const auto at = teams_.find(t.koid);
			if (at == teams_.end()) {
				return;
			}
			obj::Kernel<HostKernel::World, core::object::Kinds<HostKernel::World>>::Pinned p;
			if (k_->kernel.lookup(table_, at->second, 0, 0, p) == obj::Status::ok) {
				(void)core::sched::Reap<P>::kill(core::object::domain_of(*p.obj), -9);
			}
		});
	}
	ExitStatus wait(Team t)
	{
		if (std::this_thread::get_id() == inside_) {
			die("SysHost::wait inside enter(): the program needs this thread's core");
		}
		ExitStatus e;
		{
			std::unique_lock l(ends_mu_);
			ends_.wait(l, [&] { return exits_.contains(t.koid); });
			e.code = exits_.at(t.koid);
		}
		on_kernel([&] { // the test's handle
			if (const auto at = teams_.find(t.koid); at != teams_.end()) {
				(void)k_->kernel.cap_close(table_, at->second, false);
				teams_.erase(at);
			}
		});
		return e;
	}

	void enter(const std::function<void()>& body)
	{
		auto p = std::make_shared<Proc>();
		p->name = "the test";
		p->self = true;
		p->pid = getpid();
		p->area = static_cast<Area*>(
		    mmap(nullptr, sizeof(Area), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
		if (p->area == MAP_FAILED) {
			die("no control area");
		}
		fill_header(*p);
		if (const char* why = rt::attach(p->area, ram_fd_); why != nullptr) {
			die(why);
		}
		Team t;
		on_kernel([&] { t = make(true, {}, 0, {}, {}, p); });
		static const std::function<void()>* s_body;
		s_body = &body;
		inside_ = std::this_thread::get_id();
		rt::take(&p->area->slots[0]);
		rt::run(
		    [](uint64_t, uint64_t) {
			    (*s_body)();
			    (void)kaos_syscall(KAOS_SYS_THREAD_EXIT, 0, 0, 0, 0, 0, 0);
		    },
		    0, 0);
		inside_ = {};
		(void)wait(t);
	}

	void advance(Nanos ns)
	{
		__atomic_fetch_add(&clock_->warp_ns, ns, __ATOMIC_ACQ_REL);
		for (uint32_t i = 0; i < opt_.cores; i++) {
			kick(i);
		}
	}
	void wait_log(std::string_view text)
	{
		std::unique_lock l(log_mu_);
		logged_.wait(l, [&] { return failed_ || log_.find(text) != std::string::npos; });
	}
	std::string log() const
	{
		const std::scoped_lock l(log_mu_);
		return log_;
	}
	const HostKernel& kernel() const { return *k_; }
	std::string failures()
	{
		const std::scoped_lock l(fail_mu_);
		return std::exchange(failures_, {});
	}
	uint32_t gave_up() const { return gave_up_; }
	uint64_t pte(Team t, uint64_t va)
	{
		uint64_t e = 0;
		on_kernel([&] {
			with_entry(t, va, [&](Proc&, uint64_t& entry) {
				e = __atomic_load_n(&entry, __ATOMIC_RELAXED);
			});
		});
		return e;
	}
	void clean(Team t, uint64_t va)
	{
		on_kernel([&] {
			with_entry(t, va, [&](Proc& p, uint64_t& entry) {
				__atomic_fetch_and(&entry, ~crucible::PTE_D, __ATOMIC_ACQ_REL);
				flush(p, &va, 1);
			});
		});
	}
	template <class F> void with_entry(Team t, uint64_t va, F&& f)
	{
		for (const std::shared_ptr<Proc>& p : processes()) {
			uint64_t bytes = 0;
			if (uint64_t* const e =
			        p->koid == t.koid && p->root != 0 ? entry(p->root, va, bytes) : nullptr;
			    e != nullptr) {
				f(*p, *e);
			}
		}
	}
	void dma(uint64_t at, std::byte* to, const std::byte* from, size_t n)
	{
		while (n != 0) {
			const uint64_t in = at % kPageBytes, part = std::min<uint64_t>(kPageBytes - in, n);
			if (at < kRamBase || at >= kRamBase + clock_at_) {
				fail("a device reaches for memory that is not there");
				return;
			}
			std::byte* const here = m_->phys(at, part);
			if (from != nullptr) {
				if (k_->loans(uint32_t(at / kPageBytes)) == 0) {
					fail("a device wrote to a page that is not on loan to it");
					return;
				}
				raw_copy(here, from, part);
				from += part;
			} else {
				raw_copy(to, here, part);
				to += part;
			}
			at += part;
			n -= part;
		}
	}
	void line(uint32_t source, bool up, bool level) { m_->wire(source, up, level); }
	uint32_t process_count() const { return process_count_; }
	auto statuses() const
	{
		const std::scoped_lock l(log_mu_);
		return statuses_;
	}

	void end_all()
	{
		std::vector<uint64_t> koids;
		on_kernel([&] {
			for (const auto& [koid, h] : teams_) {
				koids.push_back(koid);
			}
		});
		for (const uint64_t koid : koids) {
			kill({koid});
		}
		for (const uint64_t koid : koids) {
			(void)wait({koid});
		}
		// The reclaim threads have the rest.
		const uint64_t end = host_now() + 5'000'000'000;
		while (k_->frames_out.load() > frames_ && host_now() < end) {
			if (opt_.board != nullptr) { // it is off now: what its devices had comes back
				on_kernel([&] { k_->devices_stopped(); });
			}
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}
		if (const uint64_t n = k_->frames_out.load(); n > frames_) {
			fail(std::to_string(n - frames_) + " frames were kept");
			frames_ = n;
		}
		if (const uint32_t n = process_count_; n != 0) {
			fail(std::to_string(n) + " processes were left");
		}
	}

	// The kernel may be running: what this says of it is a glance.
	[[clang::disable_sanitizer_instrumentation]] std::string dump() const
	{
		std::string s;
		static constexpr const char* kSlots[] = {"Kernel", "User", "Claimed", "Dead"};
		const std::shared_lock l(mu_);
		for (const auto& [f, t] : threads_) {
			const Proc& p = *t->proc;
			const auto n = uint32_t(look(t->s->state));
			s += "  " + p.name + " (domain " + std::to_string(p.koid) + ", process " +
			     std::to_string(p.pid) + (p.dead() ? ", gone" : "") + ") thread " +
			     std::to_string(t->koid) + ", slot " + std::to_string(t->slot) + " " +
			     (n < 4 ? kSlots[n] : "?");
			for (uint32_t c = 0; c < opt_.cores; c++) {
				const ThreadSlot* on = P::current(c);
				if (on != nullptr && &Threads::saved(*const_cast<ThreadSlot*>(on)).frame == f) {
					s += ", on core " + std::to_string(c);
				}
			}
			s += t->last == Entry::Syscall ? ", call " + std::to_string(t->number)
			     : t->last == Entry::Fault ? ", a fault"
			     : t->last == Entry::Tick  ? ", stopped by a tick"
			                               : ", new";
			s += '\n';
		}
		s += "  idle cores " + std::to_string(idle_) + ", ticks " + std::to_string(ticks()) + "\n";
		return s;
	}

	void on_kernel(const std::function<void()>& f)
	{
		std::mutex mu;
		std::condition_variable cv;
		bool done = false;
		post([&] {
			f();
			const std::scoped_lock l(mu);
			done = true;
			cv.notify_all();
		});
		std::unique_lock l(mu);
		cv.wait(l, [&] { return done; });
	}

	kaos_start_info* info_ = nullptr; // enter's, at its address in the window

	[[noreturn]] void die(const std::string& why) const
	{
		std::fprintf(stderr, "SysHost: %s\n", why.c_str());
		if (k_ != nullptr) {
			std::fprintf(stderr, "%s", dump().c_str());
			if (const std::string text = log(); !text.empty()) {
				std::fprintf(stderr, "the log:\n%s\n", text.c_str());
			}
			if (opt_.chaos) {
				std::fprintf(stderr, "chaos seed %llu\n",
				             static_cast<unsigned long long>(*opt_.chaos));
			}
		}
		for (const std::shared_ptr<Proc>& p : processes()) {
			if (!p->self && p->pid > 0) {
				(void)::kill(p->pid, SIGKILL);
			}
		}
		(void)std::fflush(nullptr);
		std::_Exit(1);
	}

  private:
	using World = HostKernel::World;
	static constexpr uint64_t kRamBase = 0x8000'0000;

	// ---- Start -------------------------------------------------------------------------------

	std::byte* frame(uint64_t pfn) const
	{
		return static_cast<std::byte*>(World::table_frame(pfn));
	}
	void start_clock()
	{
		// The last page of RAM: the kernel gives it to nobody (keep_last_frame).
		clock_at_ = opt_.ram - kPageBytes;
		clock_ = static_cast<ClockPage*>(mmap(nullptr, kPageBytes, PROT_READ | PROT_WRITE,
		                                      MAP_SHARED, ram_fd_, off_t(clock_at_)));
		if (clock_ == MAP_FAILED) {
			die("no clock page");
		}
		clock_->start_ns = host_now();
		clock_->manual = opt_.clock == ClockMode::Manual ? 1 : 0;
	}
	void prepare()
	{
		const uint64_t support = k_->frame_alloc();
		k_->support = reinterpret_cast<kaos_support_page*>(frame(support));
		support_at_ = (support << 12) - kRamBase;
		kaos_support_page& s = *k_->support;
		const core::time::Clock clock = core::time::clock_for(m_->config().timebase_hz);
		s.magic = KAOS_SUPPORT_MAGIC;
		s.abi_version = KAOS_ABI_VERSION;
		s.page_size = kPageBytes;
		s.paging_mode = 48;
		s.user_va_min = kWindowBase;
		s.user_va_end = kWindowEnd;
		s.support_page_va = kSupportVa;
		s.timebase_hz = clock.hz;
		s.ticks_to_ns_mult = clock.mult;
		s.ticks_to_ns_shift = clock.shift;
		s.cores_online = opt_.cores;
		s.isa_common = KAOS_ISA_RV64GC;
		s.platform_flags =
		    uint64_t{KAOS_PLAT_SV48} | KAOS_PLAT_USER_RDTIME |
		    (opt_.noncoherent != ~uint64_t{0} ? 0U : uint32_t{KAOS_PLAT_DMA_COHERENT}) |
		    (opt_.svpbmt ? uint32_t{KAOS_PLAT_SVPBMT} : 0U);
		s.dma_fence = KAOS_DMA_FENCE_COHERENT;
		s.cbom_block_size = opt_.noncoherent != ~uint64_t{0} ? 64 : 0;
		s.entropy_credited = 1;
		s.core_class_count = 1;
		s.core_class[0].isa = s.isa_common;
		s.core_class[0].capacity = 1024;
		for (uint32_t i = 0; i < opt_.cores; i++) {
			s.core_to_hart[i] = uint32_t(m_->config().hartid(i));
		}
		count_memory();
		m_->on_core(0, [&] {
			if (obj::table_init<World>(table_) != obj::Status::ok) {
				die("no table");
			}
			// Its first page of handles is its for good, and no domain's: before the frames are
			// counted.
			const ObjRef any = fresh(1, 0);
			uint64_t h = 0;
			must(k_->kernel.install(table_, Vm::at(any).header, any.gen, kReadRights, true, h),
			     "a handle");
			must(k_->kernel.cap_close(table_, h, false), "a handle");
			Vm::abandon(any);
			mem::Pfn first = mem::kNoPfn;
			for (uint32_t i = 0; i < KAOS_LOG_PAGES; i++) {
				const mem::Pfn p = FrameWorld::alloc(false);
				first = i == 0 ? p : first;
				if (p == mem::kNoPfn || p != first + i) {
					die("the log's pages are not one after another");
				}
			}
			ring_ = core::debug::LogRing<World>(frame(first));
			make_of(
			    KAOS_LOG_PAGES, [&](uint64_t page) { return uint32_t(first + page); }, log_ref_);
			if (opt_.bootfs.empty()) {
				return;
			}
			std::string manifest;
			for (const std::string& line : opt_.bootfs) {
				manifest += line + "\n";
			}
			if (const std::string e =
			        bootfs::build(manifest, KAOS_HOST_STUBS, image_, {kWindowBase, kWindowEnd});
			    !e.empty()) {
				die("the boot image: " + e);
			}
			damage();
			image_.image.resize(bootfs::round_up_page(image_.image.size()));
			image_pages_ = image_.image.size() / kPageBytes;
			image_ref_ = memory_of_bytes(image_.image);
		});
	}

	void damage()
	{
		bootfs::Bootfs fs;
		if (opt_.flaws.damaged.empty() ||
		    bootfs::Bootfs::open(image_.image, fs) != bootfs::BootfsError::Ok) {
			return;
		}
		const auto file = fs.find({opt_.flaws.damaged.data(), opt_.flaws.damaged.size()});
		if (!file) {
			die("no such file to damage: " + opt_.flaws.damaged);
		}
		const bootfs::Bytes b = fs.data(*file);
		image_.image[size_t(b.data() - image_.image.data()) + b.size() - 1] ^= 1;
	}
	void count_memory() // four times a second
	{
		const uint64_t now = P::now_ns(), all = opt_.ram / kPageBytes;
		if (counted_ != 0 && now - counted_ < 250'000'000) {
			return;
		}
		counted_ = now;
		core::publish_memory<World>(*k_->support, all, all - k_->frames_out.load(), now);
	}

	void must(uint32_t status, const char* what) const
	{
		if (status != KAOS_OK) {
			die(std::string(what) + ": status " + std::to_string(status));
		}
	}
	void must(obj::Status s, const char* what) const { must(uint32_t(s), what); }

	template <class Of> void make_of(uint64_t pages, Of&& of, ObjRef& out)
	{
		must(Vm::create_of(pages, k_->koids[World::core()], std::forward<Of>(of), out), "a memory");
	}
	template <class Bytes> ObjRef memory_of_bytes(const Bytes& bytes)
	{
		ObjRef r{};
		make_of((bytes.size() + kPageBytes - 1) / kPageBytes,
		        [&](uint64_t page) {
			        const mem::Pfn p = FrameWorld::alloc(false);
			        if (p == mem::kNoPfn) {
				        die("no frames for a file");
			        }
			        const size_t at = page * kPageBytes,
			                     n = std::min(bytes.size() - at, kPageBytes);
			        std::memcpy(frame(p), reinterpret_cast<const std::byte*>(bytes.data()) + at, n);
			        return uint32_t(p);
		        },
		        r);
		return r;
	}
	ObjRef fresh(uint64_t pages, uint32_t owner, uint64_t flags = 0)
	{
		ObjRef r{};
		must(Vm::create(owner, pages, flags, pages, k_->koids[World::core()], r), "a memory");
		return r;
	}
	std::byte* page_of(const ObjRef& r, uint64_t page)
	{
		const mem::Pfn p = Vm::make_page(Vm::at(r), page);
		if (p == mem::kNoPfn) {
			die("no memory for a program");
		}
		return frame(p);
	}
	uint64_t give(DomainSlot& d, const ObjRef& r, uint32_t rights)
	{
		uint64_t h = 0;
		must(k_->kernel.install(d.table, Vm::at(r).header, r.gen, rights, true, h), "a handle");
		return h;
	}
	void map(DomainSlot& d, const ObjRef& r, uint64_t first, uint64_t pages, uint64_t va,
	         uint32_t prot)
	{
		const uint32_t rights =
		    uint32_t{KAOS_RIGHT_MAP_READ} |
		    ((prot & KAOS_PROT_WRITE) != 0 ? uint32_t{KAOS_RIGHT_MAP_WRITE} : 0) |
		    ((prot & KAOS_PROT_EXEC) != 0 ? uint32_t{KAOS_RIGHT_MAP_EXEC} : 0);
		uint64_t h = 0;
		must(k_->kernel.install(table_, Vm::at(r).header, r.gen, rights, true, h), "a handle");
		{
			decltype(k_->kernel)::Pinned p;
			must(k_->kernel.lookup(table_, h, 0, 0, p), "a handle");
			bool prefill = false;
			uint64_t at = va;
			must(Vm::map(d, p, first, pages, va, true, uint8_t(prot), at, prefill), "a mapping");
		}
		must(k_->kernel.cap_close(table_, h, false), "a handle");
	}

	// A domain with one thread, started: init's, enter's (with `self`, and no program) or a test's
	// own. On core 0, as the kernel.
	Team make(bool first, const ObjRef& file, uint64_t file_page, bootfs::Bytes elf,
	          const StartSet& set, const std::shared_ptr<Proc>& self)
	{
		obj::KoidBlock& koids = k_->koids[World::core()];
		uint64_t mine = 0;
		must(Threads::domain_create(0, first ? kFirstAuthorities : set.authorities, kDomainRights,
		                            table_, koids, mine),
		     "a domain");
		decltype(k_->kernel)::Pinned pin;
		must(k_->kernel.lookup(table_, mine, 0, 0, pin), "a handle");
		DomainSlot& d = core::object::domain_of(*pin.obj);
		const uint64_t koid = d.header.koid;
		uint64_t pc = kWindowBase;
		if (self == nullptr) {
			bootfs::LoadPlan plan;
			if (const auto e = bootfs::load_plan(elf, plan, {kWindowBase, kWindowEnd});
			    e != bootfs::ElfError::Ok) {
				die(std::string("a stub is wrong: ") + bootfs::error_name(e));
			}
			for (uint32_t i = 0; i < plan.count; i++) { // a stub has nothing to write
				const bootfs::Segment& s = plan.segments[i];
				map(d, file, file_page + s.offset / kPageBytes,
				    bootfs::round_up_page(s.mem_size) / kPageBytes, s.va,
				    uint32_t{KAOS_PROT_READ} | KAOS_PROT_EXEC);
			}
			pc = plan.entry;
		}
		const uint32_t me = d.space.domain;
		const uint64_t start_va = Vm::window_end(d) - kPageBytes, msg_va = start_va - kPageBytes;
		const uint64_t stack_top = msg_va - kPageBytes;
		const ObjRef stack = fresh(kStackPages, me), msg = fresh(1, me, KAOS_MEM_EAGER),
		             page = fresh(1, me);
		mem::Pfn msg_frame = mem::kNoPfn;
		(void)page_of(msg, 0);
		must(Vm::hold_page(Vm::at(msg), 0, msg_frame), "a message page");
		map(d, stack, 0, kStackPages, stack_top - KAOS_INIT_STACK_SIZE, kReadWrite);
		map(d, msg, 0, 1, msg_va, kReadWrite);
		map(d, page, 0, 1, start_va, KAOS_PROT_READ);

		std::byte* const at = page_of(page, 0);
		auto& info = *reinterpret_cast<kaos_start_info*>(at);
		info.magic = KAOS_START_MAGIC;
		info.abi_version = KAOS_ABI_VERSION;
		info.msg_page = msg_va;
		info.stack_base = stack_top - KAOS_INIT_STACK_SIZE;
		info.stack_size = KAOS_INIT_STACK_SIZE;
		must(k_->kernel.install(d.table, d.header, obj::generation(d.header.state), kDomainRights,
		                        true, info.domain),
		     "a handle");
		kaos_sched_config cfg{};
		cfg.kind = KAOS_SCHED_FIXED;
		cfg.priority = uint8_t(first ? uint32_t{KAOS_INIT_PRIORITY} : set.priority);
		must(Sched::context_create(cfg, false, me, kContextRights, d.table, koids, info.sched),
		     "a context");
		decltype(k_->kernel)::Pinned sched, thread;
		must(k_->kernel.lookup(d.table, info.sched, 0, 0, sched), "a handle");
		const char name[KAOS_THREAD_NAME_MAX] = "main";
		must(Threads::thread_create(d, core::sched::context_of(*sched.obj),
		                            {.pc = pc,
		                             .sp = stack_top,
		                             .arg0 = start_va,
		                             .arg1 = kSupportVa,
		                             .name = name,
		                             .msg_pfn = uint32_t(msg_frame)},
		                            kThreadRights, d.table, info.thread),
		     "a thread");
		if (first) {
			boot::Report report;
			report.freeze({.boot_ns = P::now_ns(),
			               .vm_mode = 48,
			               .intc = uint8_t(m_->facts().intc.kind),
			               .credited_entropy = 1,
			               .cores_started = opt_.cores,
			               .harts_seen = opt_.cores});
			const ObjRef tree = opt_.devicetree.empty() ? memory_of_bytes(m_->dtb())
			                                            : memory_of_bytes(opt_.devicetree);
			const ObjRef facts = memory_of_bytes(std::span(
			    reinterpret_cast<const std::byte*>(&report.pages()), sizeof(boot::ReportPages)));
			const ObjRef seed = fresh(1, 0);
			auto& e = *reinterpret_cast<kaos_entropy_page*>(page_of(seed, 0));
			e.magic = KAOS_ENTROPY_MAGIC;
			e.length = 64;
			e.credited = 1;
			e.sources = KAOS_ENTROPY_RNG_SEED;
			(void)getentropy(e.seed, e.length);
			if (image_pages_ != 0) {
				info.bootfs = give(d, image_ref_, kReadRights | KAOS_RIGHT_MAP_EXEC);
			}
			info.devicetree = give(d, tree, kReadRights);
			info.platform_report = give(d, facts, kReadRights);
			info.log_ring = give(d, log_ref_, kReadRights);
			info.entropy = give(d, seed, kReadRights | KAOS_RIGHT_MAP_WRITE);
			for (const ObjRef& r : {tree, facts, seed}) {
				Vm::abandon(r);
			}
		}
		auto* word = reinterpret_cast<uint64_t*>(at + sizeof(kaos_start_info));
		for (const StartSet::Grant& g : set.handles) {
			decltype(k_->kernel)::Pinned from;
			const std::shared_ptr<Proc> test = entered_.lock();
			if (test == nullptr) {
				die("StartSet::handles are the entered domain's, and there is none");
			}
			must(k_->kernel.lookup(test->d->table, g.handle, 0, g.rights, from),
			     "a granted handle");
			must(k_->kernel.install(d.table, *from.obj, from.gen, g.rights, true, *word++),
			     "a granted handle");
		}
		for (const uint64_t w : set.words) {
			*word++ = w;
		}
		for (const ObjRef& r : {stack, msg, page}) {
			Vm::abandon(r);
		}
		teams_[koid] = mine;
		if (self != nullptr) {
			self->d = &d;
			self->koid = koid;
			self->gen = obj::generation(d.header.state);
			info_ = reinterpret_cast<kaos_start_info*>(start_va);
			entered_ = self;
			const std::unique_lock l(mu_);
			domains_[&d] = self;
		}
		must(k_->kernel.lookup(d.table, info.thread, 0, 0, thread), "a handle");
		must(Sched::start(core::sched::thread_of(*thread.obj)), "a start");
		return {koid};
	}

	void fill_header(Proc& p)
	{
		Header& h = p.area->header;
		h.magic = kMagic;
		h.version = kVersion;
		h.window_base = kWindowBase;
		h.window_bytes = kWindowBytes;
		h.support_at = support_at_;
		h.clock_at = clock_at_;
		h.cores = opt_.cores;
		h.build = kBuild;
		h.foreign_deliver = opt_.foreign_faults == Options::Deliver ? 1 : 0;
		h.spin = spin_;
		h.flaws = opt_.flaws.program;
		h.edges_off = opt_.flaws.edges_off;
		h.max_maps = opt_.flaws.max_maps;
		h.parent = p.self ? 0 : uint32_t(getpid());
		h.stop_first = !opt_.stop_first.empty() && p.name == opt_.stop_first ? 1 : 0;
	}

	void spawn(Proc& p)
	{
		p.area_fd = high(memfd_create("kaos-area", MFD_CLOEXEC));
		if (p.area_fd < 0 || ftruncate(p.area_fd, sizeof(Area)) != 0) {
			die("no control area");
		}
		p.area = static_cast<Area*>(
		    mmap(nullptr, sizeof(Area), PROT_READ | PROT_WRITE, MAP_SHARED, p.area_fd, 0));
		if (p.area == MAP_FAILED) {
			die("no control area");
		}
		fill_header(p);
		int out[2];
		if (pipe2(out, O_CLOEXEC) != 0) {
			die("no pipe");
		}
		p.err = high(out[0]);
		(void)fcntl(p.err, F_SETFL, O_NONBLOCK);
		out[1] = high(out[1]);
		posix_spawn_file_actions_t files;
		posix_spawn_file_actions_init(&files);
		for (const auto& [from, to] : {std::pair{out[1], 1}, std::pair{out[1], 2},
		                               std::pair{p.area_fd, kAreaFd}, std::pair{ram_fd_, kRamFd}}) {
			posix_spawn_file_actions_adddup2(&files, from, to);
		}
		posix_spawnattr_t a;
		posix_spawnattr_init(&a);
		sigset_t none, all;
		sigemptyset(&none);
		sigfillset(&all);
		posix_spawnattr_setsigmask(&a, &none);
		posix_spawnattr_setsigdefault(&a, &all);
		posix_spawnattr_setflags(&a, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
		const std::string path = std::string(KAOS_HOST_PROGRAMS "/") + p.name;
		char* argv[] = {p.name.data(), nullptr};
		const int r = posix_spawn(&p.pid, path.c_str(), &files, &a, argv, environ);
		posix_spawnattr_destroy(&a);
		posix_spawn_file_actions_destroy(&files);
		::close(out[1]);
		if (r != 0) {
			die("cannot start " + path + ": " + error_text(r));
		}
		p.pidfd = int(syscall(SYS_pidfd_open, p.pid, 0));
		if (p.pidfd < 0) {
			die("no pidfd");
		}
		process_count_++;
		if (p.area->header.stop_first != 0) {
			std::fprintf(stderr, "%s waits: gdb -p %d, then `signal SIGCONT`\n", p.name.c_str(),
			             int(p.pid));
		}
	}

	// ---- A thread's slot ------------------------------------------------------------------------

	std::shared_ptr<Thread> thread_of(const Frame& f) const
	{
		const std::shared_lock l(mu_);
		const auto at = threads_.find(&f);
		return at != threads_.end() ? at->second : nullptr;
	}
	std::shared_ptr<Proc> process_of(const DomainSlot& d) const
	{
		const std::shared_lock l(mu_);
		const auto at = domains_.find(&d);
		return at != domains_.end() ? at->second : nullptr;
	}
	std::vector<std::shared_ptr<Proc>> processes() const
	{
		std::vector<std::shared_ptr<Proc>> all;
		const std::shared_lock l(mu_);
		all.reserve(domains_.size());
		for (const auto& [d, p] : domains_) {
			all.push_back(p);
		}
		return all;
	}

	// The last part of the executable's path in the startup block at `block` (LLD-03.1 §3.1). The
	// block is sealed memory, all of it mapped with the call that mapped it.
	std::string program_of(uint32_t core, uint64_t block)
	{
		const auto read = [&](uint64_t va, void* to, uint64_t n) {
			for (uint64_t i = 0; i < n; i++) {
				const host::Walk w = m_->walk_tables(m_->core(core).root, va + i);
				if (!w.ok || (w.pte & crucible::PTE_U) == 0) {
					die("runtime_loader's stub was started without a startup block");
				}
				static_cast<char*>(to)[i] = *reinterpret_cast<const char*>(m_->phys(w.pa));
			}
		};
		kaos_startup_header h{};
		read(block, &h, sizeof h);
		if (h.magic != KAOS_STARTUP_MAGIC || h.exe_path == 0) {
			die("runtime_loader's stub was started without a startup block");
		}
		std::string path;
		for (char c = 1; path.size() < 4096; path += c) {
			read(block + h.exe_path + path.size(), &c, 1);
			if (c == 0) {
				break;
			}
		}
		return path.substr(path.rfind('/') + 1);
	}

	// The thread's first run. A trap: the kernel has first to bring in its code.
	std::optional<Trap> bind(uint32_t core, Frame& f, std::shared_ptr<Thread>& out)
	{
		ThreadSlot& me = *P::current(core);
		DomainSlot& d = Threads::domain_at(me.domain);
		std::shared_ptr<Proc> p = process_of(d);
		if (p == nullptr) {
			const host::Walk w = m_->walk_tables(m_->core(core).root, f.pc);
			if (!w.ok || (w.pte & crucible::PTE_X) == 0 || (w.pte & crucible::PTE_A) == 0) {
				return Trap{kFetchFault, f.pc};
			}
			char head[kStubBytes] = {};
			std::memcpy(head, m_->phys(w.pa),
			            std::min(kPageBytes - w.pa % kPageBytes, uint64_t{kStubBytes} - 1));
			if (std::memcmp(head, kStubMagic, 8) != 0) {
				die("a domain started at code that is not a host stub");
			}
			p = std::make_shared<Proc>();
			p->name = head + 8;
			if (p->name == "@startup") { // runtime_loader's: the program is in the startup block
				p->name = program_of(core, f.x[reg(10)]);
			}
			p->d = &d;
			p->koid = d.header.koid;
			p->gen = obj::generation(__atomic_load_n(&d.header.state, __ATOMIC_RELAXED));
			spawn(*p);
			{
				const std::unique_lock l(mu_);
				domains_[&d] = p;
			}
			{
				const std::scoped_lock l(watch_mu_);
				watched_.push_back(p);
			}
			poke();
		}
		auto t = std::make_shared<Thread>();
		t->proc = p;
		t->koid = me.header.koid;
		t->slot = take_slot(*p);
		t->s = &p->area->slots[t->slot];
		Slot& s = *t->s;
		s.start_pc = f.pc;
		s.start_a0 = f.x[reg(10)];
		s.start_a1 = f.x[reg(11)];
		s.start_tp = f.x[reg(4)];
		__atomic_store_n(&p->area->header.domain, p->d->header.koid, __ATOMIC_RELAXED);
		s.koid = me.header.koid;
		s.exit_word = me.exit_word;
		s.resume = Resume::Return;
		if (t->slot != 0) {
			if (f.pc >= kWindowBase && f.pc - kWindowBase < kWindowBytes) {
				die("a second thread of " + p->name + " starts at RV64 code");
			}
			s.tid = 0;
			const std::scoped_lock l(p->fill);
			Request& q = p->area->request;
			q.op = Op::Thread;
			q.slot = t->slot;
			if (const int r = ask(*p); r != 0 && !p->dead()) {
				die("no host thread for " + p->name + ": " + error_text(-r));
			}
		}
		const std::unique_lock l(mu_);
		threads_[&f] = t;
		out = std::move(t);
		return std::nullopt;
	}
	uint32_t take_slot(Proc& p)
	{
		const std::scoped_lock l(p.slot_mu);
		for (uint32_t& i : p.leaving) {
			const Slot& s = p.area->slots[i];
			if (i != 0 && look(s.state) == SlotState::Kernel && s.entry == Entry::Gone) {
				return std::exchange(i, 0); // slot 0 is the process's first thread's, for good
			}
		}
		if (p.next_slot == kSlotsPerDomain) {
			die(p.name + " has more threads than slots");
		}
		return p.next_slot++;
	}
	// Its host thread is there, in the slot.
	bool arrived(uint32_t core, Thread& t)
	{
		for (;;) {
			const uint32_t seen = kicks_[core].load(std::memory_order_acquire);
			if (look(t.s->tid) != 0) {
				t.proc->came.store(true, std::memory_order_relaxed);
				return true;
			}
			if (m_->event_due(core)) {
				return false;
			}
			wait_any({{&t.s->tid, 0, true}, {&kicks_[core], seen, false}}, timer(core));
		}
	}

	void hand(Thread& t)
	{
		if (t.proc->self && __tsan_release != nullptr) {
			__tsan_release(t.s);
		}
		put(t.s->state, SlotState::User);
		wake(&t.s->state, true);
	}
	// Its registers are in `f`, as the kernel left them.
	void resume(Thread& t, const Frame& f)
	{
		Slot& s = *t.s;
		s.resume = Resume::Return;
		if (t.last != Entry::Gone) {
			const bool call = t.last == Entry::Syscall;
			for (uint32_t i = 0; i < 5 && call; i++) {
				s.r[i] = f.x[reg(10) + i];
			}
			for (uint32_t i = 0; i < 6 && !call; i++) {
				s.regs[i] = f.x[reg(10) + i];
			}
			if ((f.pc != t.pc || f.x[reg(2)] != t.sp) && !opt_.flaws.resume_ignored) {
				for (uint32_t i = 0; i < 6; i++) {
					s.regs[i] = f.x[reg(10) + i];
				}
				s.resume = Resume::At;
				s.resume_pc = f.pc;
				s.resume_sp = f.x[reg(2)];
				s.resume_a0 = f.x[reg(10)];
			} else if (t.last == Entry::Fault && in_window(t.va)) {
				(void)fill(*t.proc, t.va, t.access);
			}
		}
		t.running = true;
		hand(t);
	}

	// The slot is the kernel's. What the core does: a trap, back to its events, or (nothing here)
	// it goes on waiting for the thread.
	std::optional<std::optional<Trap>> stopped(Thread& t, Frame& f)
	{
		Slot& s = *t.s;
		t.last = s.entry;
		if (s.entry == Entry::Syscall && s.a[0] == kCallSyncKey) {
			s.r[0] = KAOS_OK;
			s.r[1] = sync_key(*t.proc, s.a[1]);
			s.resume = Resume::Return;
			t.running = true;
			hand(t);
			return std::nullopt;
		}
		if (s.entry == Entry::Syscall && s.a[0] == kCallMmio) {
			s.r[0] = mmio(*t.proc, s.a[1], uint32_t(s.a[2]), s.a[3], s.a[4] != 0, s.r[1]) ? 0 : 1;
			s.resume = Resume::Return;
			t.running = true;
			hand(t);
			return std::nullopt;
		}
		if (s.entry == Entry::Syscall && s.a[0] == kCallHostIo) {
			s.r[0] = KAOS_OK;
			s.r[1] = uint64_t(host_io(*t.proc, HostIo(s.a[1]), s.a[2], s.a[3], s.a[4], s.a[5]));
			s.resume = Resume::Return;
			t.running = true;
			hand(t);
			return std::nullopt;
		}
		t.pc = s.pc;
		t.sp = s.sp;
		f.pc = s.pc;
		f.x[reg(2)] = s.sp;
		if (s.entry == Entry::Syscall) {
			t.number = s.a[0];
			f.x[reg(17)] = s.a[0];
			for (uint32_t i = 0; i < 6; i++) {
				f.x[reg(10) + i] = s.a[1 + i];
			}
			return Trap{SCAUSE_ECALL_U, 0};
		}
		for (uint32_t i = 0; i < 6; i++) {
			f.x[reg(10) + i] = s.regs[i];
		}
		if (s.entry == Entry::Tick) {
			return std::optional<Trap>{};
		}
		t.va = s.a[0];
		t.access = Access(s.a[1]);
		if (in_window(t.va)) {
			const Fill r = fill(*t.proc, t.va, t.access);
			if (r == Fill::Code) {
				die(t.proc->name + " jumped into the window: there is only RV64 code there");
			}
			if (r == Fill::Done) {
				s.resume = Resume::Return;
				t.running = true;
				hand(t);
				return std::nullopt;
			}
		}
		return Trap{t.access == Access::Execute ? kFetchFault
		            : t.access == Access::Write ? kStoreFault
		                                        : kLoadFault,
		            t.va};
	}

	// §4.6. Until the slot is the kernel's, or the process is gone.
	void preempt(Thread& t)
	{
		Slot& s = *t.s;
		put(s.declined, uint32_t{0});
		const uint64_t since = host_now();
		for (Force force = Force::No;;) {
			const SlotState now = look(s.state);
			if (now == SlotState::Kernel || t.proc->dead()) {
				break;
			}
			if (force == Force::No && look(s.declined) >= kPreemptStep) {
				put(s.force, force = Force::Step);
				stepped_++;
			} else if (force == Force::Step && host_now() - since > kPreemptPark) {
				put(s.force, force = Force::Park);
				gave_up_++;
			}
			if (now == SlotState::User) {
				(void)syscall(SYS_tgkill, t.proc->pid, look(s.tid), SIGUSR2);
			}
			wait_any({{&s.state, uint32_t(now), true}},
			         host_now() + (force == Force::No ? kPreemptRetry : 20 * kPreemptRetry));
		}
		put(s.force, Force::No);
	}

	// What the calls on a handle synchronise on (§4.10): the koid of its object, or of a bell's
	// signal, or of a badge's endpoint.
	uint64_t sync_key(Proc& p, uint64_t h)
	{
		decltype(k_->kernel)::Pinned pin;
		if (k_->kernel.lookup(p.d->table, h, 0, 0, pin) != obj::Status::ok) {
			return 0;
		}
		return HostKernel::sync_koid(*pin.obj);
	}

	// A register access; false: no register is mapped there for it.
	bool mmio(Proc& p, uint64_t va, uint32_t size, uint64_t value, bool write, uint64_t& out)
	{
		uint64_t pa = 0;
		bool code = false;
		{
			const std::scoped_lock l(p.fill);
			const int prot =
			    in_window(va) ? allowed(p, va, pa, code, write ? Access::Write : Access::Read) : 0;
			if (prot == 0 || (write && prot != kHostReadWrite)) {
				return false;
			}
		}
		if (pa >= kRamBase && pa < kRamBase + opt_.ram) {
			die(p.name + " takes memory for registers");
		}
		if (opt_.board == nullptr) {
			die(p.name + " has registers, and the test no board");
		}
		pa += va % kPageBytes;
		if (write) {
			opt_.board->write(pa, size, value);
		} else {
			out = opt_.board->read(pa, size);
		}
		return true;
	}

	// kaos/syshost/host_io.h.
	int64_t host_io(const Proc& p, HostIo op, uint64_t file, uint64_t at, uint64_t va, uint64_t n)
	{
		const bool of_file = op <= HostIo::Write;
		if ((of_file && file >= opt_.files.size()) || n > kHostIoBytes) {
			return -1;
		}
		const int fd = of_file ? opt_.files[file] : -1;
		if (op == HostIo::Size) {
			struct stat s{};
			return fstat(fd, &s) == 0 ? s.st_size : -1;
		}
		std::vector<std::byte> bytes(n);
		const auto user = [&](bool to_user, uint64_t part) {
			iovec mine{bytes.data(), part}, theirs{reinterpret_cast<void*>(va), part};
			return syscall(to_user ? SYS_process_vm_writev : SYS_process_vm_readv, p.pid, &mine,
			               1UL, &theirs, 1UL, 0UL) == long(part);
		};
		switch (op) {
		case HostIo::Read: {
			const ssize_t got = pread(fd, bytes.data(), n, off_t(at));
			return got < 0 || user(true, uint64_t(got)) ? got : -1;
		}
		case HostIo::Write:
			return user(false, n) ? pwrite(fd, bytes.data(), n, off_t(at)) : -1;
		case HostIo::DmaRead:
			dma(at, bytes.data(), nullptr, n);
			return user(true, n) ? int64_t(n) : -1;
		default:
			if (!user(false, n)) {
				return -1;
			}
			dma(at, nullptr, bytes.data(), n);
			return int64_t(n);
		}
	}

	// ---- The window (§4.4) ---------------------------------------------------------------------

	static bool in_window(uint64_t va) { return va >= kWindowBase && va < kWindowEnd; }

	// The agent does what the request says. Under the fill lock.
	int ask(Proc& p, uint64_t until = ~uint64_t{0})
	{
		Request& q = p.area->request;
		const uint32_t seq = q.seq + 1;
		put(q.seq, seq);
		wake(&q.seq, true);
		for (;;) {
			const uint32_t ack = look(q.ack);
			if (ack == seq) {
				return q.result;
			}
			if ((p.dead() && !opt_.flaws.dead_ignored) || host_now() >= until) {
				return -ESRCH;
			}
			wait_any({{&q.ack, ack, true}, {&p.area->header.dead, 0, true}}, until);
		}
	}
	void close_off(Proc& p, uint64_t va, uint64_t bytes)
	{
		Request& q = p.area->request;
		q.op = Op::Unmap;
		q.va = va;
		q.bytes = bytes;
		(void)ask(p);
	}

	// The leaf that maps `va`, for `bytes` around it, as a walk by hardware finds it; null: none.
	uint64_t* entry(uint64_t table, uint64_t va, uint64_t& bytes) const
	{
		for (uint32_t shift = 39;; shift -= 9) {
			auto* const e =
			    reinterpret_cast<uint64_t*>(m_->phys(table, kPageBytes)) + (va >> shift & 511);
			const uint64_t now = __atomic_load_n(e, __ATOMIC_ACQUIRE);
			if ((now & crucible::PTE_V) == 0) {
				return nullptr;
			}
			if ((now & (crucible::PTE_R | crucible::PTE_X)) != 0) {
				bytes = uint64_t{1} << shift;
				return e;
			}
			if (shift == 12) {
				return nullptr;
			}
			table = frame_of(now);
		}
	}
	static uint64_t frame_of(uint64_t pte) { return (pte >> 10 & ((uint64_t{1} << 44) - 1)) << 12; }

	// What the entry for `va` lets the program do now, as protections; 0: nothing. An `access` that
	// it allows sets A and D, as hardware with Svadu does.
	int allowed(const Proc& p, uint64_t va, uint64_t& pa, bool& code,
	            std::optional<Access> access = std::nullopt) const
	{
		uint64_t bytes = 0;
		uint64_t* const e = entry(p.root, va, bytes);
		if (e == nullptr) {
			return 0;
		}
		uint64_t now = __atomic_load_n(e, __ATOMIC_ACQUIRE), set = 0;
		do {
			if ((now & crucible::PTE_V) == 0 || (now & crucible::PTE_U) == 0) {
				return 0;
			}
			set = !access                        ? 0
			      : *access != Access::Write     ? crucible::PTE_A
			      : (now & crucible::PTE_W) != 0 ? crucible::PTE_A | crucible::PTE_D
			                                     : 0;
		} while ((now & set) != set &&
		         !__atomic_compare_exchange_n(e, &now, now | set, true, __ATOMIC_ACQ_REL,
		                                      __ATOMIC_ACQUIRE));
		now |= set;
		if ((now & crucible::PTE_A) == 0) {
			return 0;
		}
		pa = frame_of(now) + (va & (bytes - 1) & ~(kPageBytes - 1));
		code = (now & crucible::PTE_X) != 0;
		const bool write = (now & crucible::PTE_W) != 0 &&
		                   ((now & crucible::PTE_D) != 0 || opt_.flaws.writable_early);
		return write ? kHostReadWrite : PROT_READ;
	}
	enum class Fill : uint8_t { Refused, Done, Code };
	Fill fill(Proc& p, uint64_t at, Access access)
	{
		const uint64_t va = at & ~(kPageBytes - 1);
		uint64_t pa = 0;
		bool code = false;
		const std::scoped_lock l(p.fill);
		const int prot = allowed(p, va, pa, code, access);
		if (access == Access::Execute) {
			return prot != 0 && code ? Fill::Code : Fill::Refused;
		}
		if (prot == 0 || (access == Access::Write && prot != kHostReadWrite)) {
			return Fill::Refused;
		}
		// Its neighbours, as far as they are one piece of RAM with the same protection.
		uint64_t first = va, end = va + kPageBytes;
		const auto same = [&](uint64_t v) {
			uint64_t there = 0;
			bool x = false;
			return in_window(v) && !p.filled.contains(v) && allowed(p, v, there, x) == prot &&
			       there == pa + (v - va);
		};
		while ((end - first) / kPageBytes < kFillAround && same(end)) {
			end += kPageBytes;
		}
		while ((end - first) / kPageBytes < kFillAround && same(first - kPageBytes)) {
			first -= kPageBytes;
		}
		Request& q = p.area->request;
		q.op = Op::Map;
		q.va = first;
		q.bytes = end - first;
		q.ram_offset = pa - (va - first) - kRamBase;
		q.prot = uint32_t(prot);
		const int r = ask(p);
		if (r < 0 && !p.dead()) {
			die("the host refuses a mapping for " + p.name + ": " + error_text(-r));
		}
		if (r == 1) { // the agent flushed everything first
			p.filled.clear();
		}
		for (uint64_t v = first; v < end; v += kPageBytes) {
			p.filled.insert(v);
		}
		return Fill::Done;
	}
	void flush(Proc& p, const uint64_t* va, uint32_t n)
	{
		if (opt_.flaws.flush_lost) {
			return;
		}
		const std::scoped_lock l(p.fill);
		if (n == 0) {
			if (!p.filled.empty()) {
				close_off(p, kWindowBase, kWindowEnd - kWindowBase);
				p.filled.clear();
			}
			return;
		}
		uint64_t first = 0, end = 0;
		for (uint32_t i = 0; i < n; i++) {
			const uint64_t v = va[i] & ~(kPageBytes - 1);
			if (p.filled.erase(v) == 0) {
				continue;
			}
			if (v != end) {
				if (end != 0) {
					close_off(p, first, end - first);
				}
				first = v;
			}
			end = v + kPageBytes;
		}
		if (end != 0) {
			close_off(p, first, end - first);
		}
	}
	// The address-space number that `p` has from here on. A new one has nothing in a hardware's
	// TLB, so what the process holds goes.
	void note_space(uint32_t core, const std::shared_ptr<Proc>& p)
	{
		const host::HostCore& c = m_->core(core);
		if (p->asid.load(std::memory_order_acquire) == int(c.asid)) {
			return;
		}
		{
			const std::unique_lock l(mu_);
			spaces_[c.asid] = p;
		}
		{
			const std::scoped_lock l(p->fill);
			p->root = c.root;
		}
		if (p->asid.load() != -1) {
			flush(*p, nullptr, 0);
		}
		p->asid.store(int(c.asid), std::memory_order_release);
	}

	// ---- Time (§4.8)
	// ------------------------------------------------------------------------------

	uint64_t timer(uint32_t core) const // in CLOCK_MONOTONIC
	{
		const uint64_t at = m_->timer_of(core);
		if (at >= kNoTimer || opt_.clock == ClockMode::Manual) {
			return ~uint64_t{0};
		}
		const uint64_t warp = __atomic_load_n(&clock_->warp_ns, __ATOMIC_ACQUIRE);
		const uint64_t when = clock_->start_ns + at * kTickNs;
		return when > warp ? when - warp : 1;
	}
	// Every core is idle: to the first timer. Under idle_mu_.
	void jump()
	{
		uint64_t first = ~uint64_t{0};
		for (uint32_t i = 0; i < opt_.cores; i++) {
			if (m_->event_due(i)) {
				return;
			}
			first = std::min(first, m_->timer_of(i));
		}
		const uint64_t now = ticks();
		if (first <= now || first >= kNoTimer) {
			return;
		}
		__atomic_fetch_add(&clock_->warp_ns, (first - now) * kTickNs, __ATOMIC_ACQ_REL);
		for (uint32_t i = 0; i < opt_.cores; i++) {
			kick(i); // what they sleep for is nearer now
		}
	}

	uint64_t random(uint32_t core) const // §4.11; asked only with a seed
	{
		thread_local std::mt19937_64 rng(opt_.chaos.value_or(0) + core);
		return rng();
	}
	void slice_over(uint32_t core)
	{
		P::sched_core(core).need_resched = 1;
		m_->send_ipi(uint64_t{1} << core, host::Ipi::kick);
	}
	uint64_t until(uint32_t core) const
	{
		return opt_.chaos ? std::min(timer(core), slice_[core]) : timer(core);
	}

	// ---- Jobs, on core 0
	// --------------------------------------------------------------------------

	void post(std::function<void()> f)
	{
		{
			const std::scoped_lock l(jobs_mu_);
			jobs_.push_back(std::move(f));
		}
		m_->send_ipi(1, host::Ipi::kick);
	}
	void run_jobs(uint32_t core)
	{
		if (core != 0) {
			return;
		}
		for (;;) {
			std::function<void()> f;
			{
				const std::scoped_lock l(jobs_mu_);
				if (jobs_.empty()) {
					return;
				}
				f = std::move(jobs_.front());
				jobs_.erase(jobs_.begin());
			}
			f();
		}
	}

	// ---- The end (§4.7)
	// -----------------------------------------------------------------------------

	void fail(const std::string& what)
	{
		{
			const std::scoped_lock l(fail_mu_);
			failures_ += what + "\n";
		}
		const std::scoped_lock l(log_mu_);
		failed_ = true;
		logged_.notify_all();
	}

	// The domain's last thread is dead, and its mappings are still there. On the core that saw it.
	void domain_over(DomainSlot& d)
	{
		if (__atomic_load_n(&d.live_threads, __ATOMIC_ACQUIRE) != 0) {
			return;
		}
		std::shared_ptr<Proc> p;
		{
			const std::unique_lock l(mu_);
			if (const auto at = domains_.find(&d); at != domains_.end()) {
				p = at->second;
				domains_.erase(at);
			}
			std::erase_if(spaces_, [&](const auto& s) { return s.second == p; });
		}
		if (p != nullptr && p->self) {
			const std::scoped_lock l(p->fill);
			p->area->request.op = Op::Detach;
			(void)ask(*p);
		} else if (p != nullptr) {
			finish(*p);
			p->expected = true;
			if (opt_.flaws.reap_late) {
				const std::scoped_lock l(ends_mu_);
				late_.emplace_back([this, p] {
					std::this_thread::sleep_for(std::chrono::milliseconds(200));
					reap(*p);
				});
			} else {
				reap(*p);
			}
		}
		const std::scoped_lock l(ends_mu_);
		if (!exits_.contains(d.header.koid)) {
			exits_[d.header.koid] = d.exit_code;
		}
		ends_.notify_all();
	}
	// The leak check and the coverage, which a killed program cannot do for itself.
	void finish(Proc& p)
	{
		if (opt_.flaws.no_finish || p.dead() || !p.came.load(std::memory_order_relaxed)) {
			return;
		}
		const std::scoped_lock l(p.fill);
		p.area->request.op = Op::Finish;
		const int r = ask(p, host_now() + kFinishLimit);
		if (r == 1) {
			read_text(p);
			fail(p.name + " leaks:\n" + last_text(p));
		} else if (r != 0 && !p.dead()) {
			fail(p.name + ": its leak check did not end");
		}
	}
	void reap(Proc& p)
	{
		(void)::kill(p.pid, SIGKILL);
		siginfo_t how{};
		while (waitid(P_PID, id_t(p.pid), &how, WEXITED) != 0 && errno == EINTR) {
		}
		process_count_--;
		if (how.si_code != CLD_KILLED || how.si_status != SIGKILL) {
			crashed(p, how);
			return;
		}
		read_text(p);
		// A sanitizer that goes on after its report must not be missed.
		for (const char* what :
		     {"WARNING: ThreadSanitizer", "ERROR: AddressSanitizer", "runtime error:"}) {
			const std::scoped_lock l(p.text_mu);
			if (p.text.find(what) != std::string::npos && !p.reported.exchange(true)) {
				fail(p.name + " has a sanitizer's report:\n" + p.text);
			}
		}
	}
	void crashed(Proc& p, const siginfo_t& how)
	{
		if (p.reported.exchange(true)) {
			return;
		}
		read_text(p);
		fail(p.name + " (domain " + std::to_string(p.koid) + ") ended by itself: " +
		     (how.si_code == CLD_EXITED ? "exit code " + std::to_string(how.si_status)
		                                : std::string("signal ") + signal_text(how.si_status)) +
		     "\n" + last_text(p));
	}
	void read_text(Proc& p)
	{
		const std::scoped_lock l(p.text_mu);
		char b[4096];
		// NOLINTNEXTLINE(clang-analyzer-unix.BlockInCriticalSection): O_NONBLOCK
		for (ssize_t n = 0; (n = read(p.err, b, sizeof b)) > 0;) {
			p.text.append(b, size_t(n));
			if (opt_.echo) {
				(void)std::fwrite(b, 1, size_t(n), stderr);
			}
			if (p.text.size() > size_t{1} << 20) {
				p.text.erase(0, p.text.size() - (size_t{1} << 19));
			}
		}
	}
	static std::string last_text(Proc& p) // 200 lines
	{
		const std::scoped_lock l(p.text_mu);
		size_t at = p.text.size();
		for (int n = 0; n < 201 && at != 0 && at != std::string::npos; n++) {
			at = at < 1 ? 0 : p.text.rfind('\n', at - 1);
		}
		return p.text.substr(at == std::string::npos ? 0 : at);
	}

	// A process that nobody ended.
	void gone(const std::shared_ptr<Proc>& p)
	{
		siginfo_t how{};
		(void)waitid(P_PID, id_t(p->pid), &how, WEXITED | WNOWAIT);
		crashed(*p, how);
		put(p->area->header.dead, uint32_t{1});
		wake(&p->area->header.dead, true);
		for (uint32_t i = 0; i < opt_.cores; i++) {
			kick(i);
		}
		post([this, p] { // its domain goes too
			if (process_of(*p->d) != p ||
			    k_->kernel.try_pin(p->d->header, p->gen) != obj::PinResult::pinned) {
				return;
			}
			(void)core::sched::Reap<P>::kill(*p->d, int64_t(KAOS_EXIT_FAULT));
			k_->kernel.unpin(p->d->header);
		});
	}
	void poke() const
	{
		const uint64_t one = 1;
		(void)!write(wake_fd_, &one, sizeof one);
	}
	void watch()
	{
		std::vector<std::shared_ptr<Proc>> all;
		while (!stopping_) {
			{
				const std::scoped_lock l(watch_mu_);
				all.insert(all.end(), watched_.begin(), watched_.end());
				watched_.clear();
			}
			std::vector<pollfd> fds{{wake_fd_, POLLIN, 0}};
			for (const auto& p : all) {
				fds.push_back({p->pidfd, POLLIN, 0});
				fds.push_back({p->err, POLLIN, 0});
			}
			(void)poll(fds.data(), fds.size(), 100);
			if (fds[0].revents != 0) {
				uint64_t n = 0;
				(void)!read(wake_fd_, &n, sizeof n);
			}
			std::vector<std::shared_ptr<Proc>> left;
			for (size_t i = 0; i < all.size(); i++) {
				if (fds[2 + 2 * i].revents != 0) {
					read_text(*all[i]);
				}
				if (fds[1 + 2 * i].revents == 0) {
					left.push_back(all[i]);
				} else if (!all[i]->expected) {
					gone(all[i]);
				}
			}
			all = std::move(left);
			if (host_now() - began_ > opt_.wall_limit && opt_.wall_limit != 0) {
				die("no end after " + std::to_string(opt_.wall_limit / 1'000'000'000) +
				    " s (Options::wall_limit)");
			}
		}
	}

	Options opt_;
	const uint64_t began_;
	// NOLINTNEXTLINE(concurrency-mt-unsafe): read before any thread starts
	const uint32_t spin_ = std::getenv("KAOS_HOST_SPIN") != nullptr ? 2000 : 0;
	int ram_fd_ = -1, wake_fd_ = -1;
	uint64_t counted_ = 0; // core 0's
	uint64_t support_at_ = 0, clock_at_ = 0;
	ClockPage* clock_ = nullptr;
	std::unique_ptr<host::HostMachine> m_;
	std::unique_ptr<HostKernel> k_;
	uint64_t frames_ = 0;
	obj::CapTable table_{};
	std::unordered_map<uint64_t, uint64_t> teams_; // koid -> handle in table_; core 0's
	bootfs::Built image_;
	uint64_t image_pages_ = 0;
	ObjRef image_ref_{}, log_ref_{};
	core::debug::LogRing<World> ring_;

	mutable std::shared_mutex mu_;
	std::unordered_map<const Frame*, std::shared_ptr<Thread>> threads_;
	std::unordered_map<const DomainSlot*, std::shared_ptr<Proc>> domains_;
	std::unordered_map<uint16_t, std::shared_ptr<Proc>> spaces_; // by address-space number
	std::weak_ptr<Proc> entered_;
	std::thread::id inside_;

	std::array<std::atomic<uint32_t>, 16> kicks_{};
	std::array<uint64_t, 16> slice_{}; // each core's own
	std::array<bool, 16> shaken_{};
	std::mutex idle_mu_;
	std::atomic<uint32_t> idle_ = 0;
	std::mutex jobs_mu_;
	std::vector<std::function<void()>> jobs_;

	mutable std::mutex log_mu_;
	std::condition_variable logged_;
	bool failed_ = false;
	std::string log_;
	std::set<std::tuple<uint64_t, uint64_t, uint64_t>> statuses_;
	std::mutex fail_mu_;
	std::string failures_;
	std::mutex ends_mu_;
	std::condition_variable ends_;
	std::vector<std::thread> late_;               // HostFlaws::reap_late's
	std::unordered_map<uint64_t, int64_t> exits_; // by koid
	std::atomic<uint32_t> gave_up_ = 0, stepped_ = 0, process_count_ = 0;

	std::mutex watch_mu_;
	std::vector<std::shared_ptr<Proc>> watched_;
	std::atomic<bool> stopping_ = false;
	std::vector<std::thread> cores_;
	std::thread watcher_;
};

SysHost::SysHost(Options o) : impl_(std::make_unique<Impl>(std::move(o)))
{
}
SysHost::~SysHost() = default;
Team SysHost::start_first()
{
	return impl_->start_first();
}
Team SysHost::start(std::string_view program, const StartSet& set)
{
	return impl_->start(program, set);
}
void SysHost::kill(Team t)
{
	impl_->kill(t);
}
ExitStatus SysHost::wait(Team t)
{
	return impl_->wait(t);
}
void SysHost::enter(const std::function<void()>& body)
{
	impl_->enter(body);
}
const kaos_start_info* SysHost::start_info() const
{
	return impl_->info_;
}
// NOLINTNEXTLINE(readability-convert-member-functions-to-static): there must be a kernel
const kaos_support_page* SysHost::support() const
{
	return reinterpret_cast<const kaos_support_page*>(kSupportVa);
}
void SysHost::advance(Nanos ns)
{
	impl_->advance(ns);
}
void SysHost::wait_log(std::string_view text)
{
	impl_->wait_log(text);
}
std::string SysHost::log() const
{
	return impl_->log();
}
const HostKernel& SysHost::kernel() const
{
	return impl_->kernel();
}
std::string SysHost::dump() const
{
	return impl_->dump();
}
std::string SysHost::failures()
{
	return impl_->failures();
}
void SysHost::end_all()
{
	impl_->end_all();
}
std::uint64_t SysHost::pte(Team t, std::uint64_t va) const
{
	return impl_->pte(t, va);
}
void SysHost::clean(Team t, std::uint64_t va)
{
	impl_->clean(t, va);
}
void SysHost::dma_read(std::uint64_t address, void* to, std::size_t bytes)
{
	impl_->dma(address, static_cast<std::byte*>(to), nullptr, bytes);
}
void SysHost::dma_write(std::uint64_t address, const void* from, std::size_t bytes)
{
	impl_->dma(address, nullptr, static_cast<const std::byte*>(from), bytes);
}
void SysHost::raise(std::uint32_t source, bool level)
{
	impl_->line(source, true, level);
}
void SysHost::lower(std::uint32_t source)
{
	impl_->line(source, false, true);
}
std::uint32_t SysHost::gave_up() const
{
	return impl_->gave_up();
}
std::uint32_t SysHost::processes() const
{
	return impl_->process_count();
}
std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> SysHost::statuses() const
{
	return impl_->statuses();
}

} // namespace kaos::hosttest
