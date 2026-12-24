// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel core over Crucible-Host (LLD-01.8 §4.12): the platform that kernel/core's templates
// run on in host tests. Frames, tables and context records are in the machine's fake RAM, so its
// MMU, TLB checks and scripts see what the kernel writes; the arenas are host memory. One kernel
// at a time in a process: the kinds' hooks are static, so this is too.
//
// With a UserSide its threads are programs in processes of their own: libsys-host (LLD-12.2 §4.1).
#pragma once

#include "machine.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <calls.hpp>
#include <cstring>
#include <enter.hpp>
#include <functional>
#include <hw/lease.hpp>
#include <kaos/object/profile.hpp>
#include <kaos/sync/native_world.hpp>
#include <mm/tlb.hpp>
#include <mutex>
#include <sched/scheduler.hpp>
#include <string>
#include <thread>
#include <vector>

namespace kaos::hosttest {

namespace host = crucible::host;
namespace sv = crucible::sv;
namespace mm = core::mm;
namespace obj = kaos::object;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

// What libsys-host does for the kernel, besides running threads (UserPort).
class UserSide
{
  public:
	UserSide() = default;
	UserSide(const UserSide&) = delete;
	UserSide& operator=(const UserSide&) = delete;
	virtual ~UserSide() = default;
	// The addresses the kernel may map: free in every program's process.
	virtual uint64_t window_base() const = 0;
	virtual uint64_t window_end() const = 0;
	// The program's own memory, which is not in the window. False: nothing is there.
	virtual bool copy(core::object::DomainSlot& d, void* k, uint64_t va, uint64_t n,
	                  bool to_user) = 0;
	virtual void thread_ended(core::sched::ThreadSlot& t) = 0; // it will not be resumed
	virtual void answered(uint64_t number, uint64_t op, uint64_t status) = 0;
	virtual void wrote(std::string_view text) = 0; // log_write's
};

class HostKernel
{
  public:
	struct Phys;
	struct TableFrames;
	struct TlbPlatform;
	struct World : sync::NativeWorld {
		static uint64_t table_frame_alloc() { return g->frame_alloc(); }
		static void* table_frame(uint64_t pfn)
		{
			if (g->uncached(mem::Pfn(pfn))) { // no direct map has it
				assert_failed(__FILE__, __LINE__, "the kernel reached for an uncached frame");
			}
			return g->m.phys(pfn << 12, 4096);
		}
		static void table_frame_free(uint64_t pfn) { g->frame_free(pfn); }
		static void table_frame_charge(uint32_t domain, int64_t n) { P::charge_frames(domain, n); }
		static uint64_t pin_limit() { return 0xFFFF - 2 * 64 - 1; }
		static uint32_t core()
		{
			const uint32_t c = g->m.current_core();
			return c == ~0u ? 0 : c;
		}
		static void spin()
		{
			if (g != nullptr && g->side != nullptr &&
			    g->parallel) { // the holder may wait for this core's answer
				g->tlb.answer_remote();
			}
			std::this_thread::yield();
		}
		static void lock(void* p)
		{
			while (exchange(p, 1, sync::Order::acquire) != 0) {
				spin();
			}
		}
	};

	// The frames as the memory objects see them (LLD-02.4 §5.1): records of the host's own.
	struct FrameWorld : World {
		static mem::Frame* frame(mem::Pfn p) { return &g->records_[p - g->base_]; }
		static uint64_t node_load(mem::Pfn p, unsigned word)
		{
			return load(&static_cast<uint64_t*>(table_frame(p))[word], sync::Order::relaxed);
		}
		static void node_store(mem::Pfn p, unsigned word, uint64_t v)
		{
			store(&static_cast<uint64_t*>(table_frame(p))[word], v, sync::Order::relaxed);
		}
		static void zero_frame(mem::Pfn p) { std::memset(table_frame(p), 0, 4096); }
		static mem::Pfn alloc(bool)
		{
			const auto p = mem::Pfn(g->frame_alloc());
			if (p != mem::kNoPfn) {
				mem::set_counts<FrameWorld>(p, 0, 1);
				mem::set_meta<FrameWorld>(
				    p, {.link = 0, .dma_loans = 0, .state = mem::FrameState::Allocated, .pool = 0});
			}
			return p;
		}
		static void free(mem::Pfn p)
		{
			mem::set_meta<FrameWorld>(p, {});
			g->frame_free(p);
		}
		// Runs from the RAM not used yet, wherever `w` says.
		static mem::Pfn run_alloc(uint8_t order, const mem::Within& w, bool uncached)
		{
			const auto p = mem::Pfn(g->run_alloc(uint64_t{1} << order, w));
			for (uint64_t i = 0; p != mem::kNoPfn && i < uint64_t{1} << order; i++) {
				mem::set_counts<FrameWorld>(mem::Pfn(p + i), 0, 1);
				tag(mem::Pfn(p + i), uncached && order <= mem::kBlockOrder);
			}
			return p;
		}
		static bool run_convert(mem::Pfn p)
		{
			for (uint32_t i = 0; i < 1U << mem::kBlockOrder; i++) {
				tag(p + i, true);
			}
			g->converted++;
			return true;
		}
		static void run_free(mem::Pfn p, uint64_t frames)
		{
			for (uint64_t i = 0; i < frames; i++) {
				free(mem::Pfn(p + i));
			}
		}
		static void run_zero(mem::Pfn p)
		{
			std::memset(g->m.phys(uint64_t{p} << 12, 4096), 0, 4096);
		}
		static mem::Pfn alloc_within(const mem::Within& w, bool uncached)
		{
			if (const auto p = uncached ? mem::kNoPfn : mem::Pfn(g->reuse_within(w));
			    p != mem::kNoPfn) {
				mem::set_counts<FrameWorld>(p, 0, 1);
				tag(p, false);
				return p;
			}
			return run_alloc(0, w, uncached); // zeroed too
		}

	  private:
		static void tag(mem::Pfn p, bool uncached)
		{
			mem::set_meta<FrameWorld>(
			    p, {.link = 0,
				    .dma_loans = 0,
				    .state = mem::FrameState::Allocated,
				    .pool = mem::pool_byte(uncached ? mem::Pool::Attr : mem::Pool::General,
				                           mem::kNotHead)});
		}

	  public:
		static uint32_t count_limit() { return g->count_limit; }
	};
	uint32_t count_limit = ~0u - 129;

	// The platform of enter.hpp, threads.hpp and what they use.
	struct P {
		using W = World;
		using F = FrameWorld;
		static Phys& phys() { return g->phys; }
		static TableFrames& tables() { return g->tables; }
		static mm::Tlb<TlbPlatform>& tlb() { return g->tlb; }
		static void charge_frames(uint32_t domain, int64_t n)
		{
			if (domain != 0) {
				(void)World::fetch_add(&Threads::domain_at(domain).frames_used, uint64_t(n),
				                       sync::Order::relaxed);
			}
		}
		static bool unmap_all(core::object::DomainSlot& d) { return Vm::teardown_step(d); }
		static void step_abandon(core::sched::ThreadSlot& t) { Hw::step_abandon(t); }
		static uint64_t vec_frames() { return g->vec_frames(); }
		static obj::Kernel<W, core::object::Kinds<W>>& objects() { return g->kernel; }
		static uint64_t context_alloc() { return g->frame_alloc(); }
		static void context_free(uint64_t pfn) { g->frame_free(pfn); }
		static crucible::ThreadContext* context_at(uint64_t pfn)
		{
			return reinterpret_cast<crucible::ThreadContext*>(g->m.phys(pfn << 12, 4096));
		}
		static uint64_t context_pfn(uint64_t va)
		{
			return g->m.phys_of(reinterpret_cast<void*>(va)).value_or(0) >> 12;
		}
		static uint64_t vlenb() { return g->vlenb; }
		static uint64_t vec_alloc() { return g->frame_alloc(g->vec_frames()); }
		static void vec_free(uint64_t pfn)
		{
			for (uint64_t i = 0; i < g->vec_frames(); i++) {
				g->frame_free(pfn + i);
			}
		}
		static bool space_create(sv::Space& s, uint32_t domain)
		{
			return sv::space_init(s, g->phys, g->tables, g->kroot, domain) == sv::Status::ok;
		}
		static void space_destroy(sv::Space& s) { g->space_destroy(s); }
		static void domain_empty(core::object::DomainSlot& d)
		{
			if (g->on_domain_empty) {
				g->on_domain_empty(d);
			}
			core::sched::Reap<P>::kick(d);
		}
		static core::sched::ThreadSlot* current(uint32_t core) { return g->current[core]; }
		static void call(uint32_t core, core::sched::ThreadSlot& t, crucible::Frame& f)
		{
			g->on_call(core, t, f);
		}
		static void on_timer(uint32_t core)
		{
			if (g->on_timer) {
				g->on_timer(core);
			}
		}
		static void on_interrupt(uint32_t core, const crucible::Cause& c)
		{
			if (c.kind == crucible::TrapKind::External) {
				g->lines.take_lines();
				return;
			}
			g->tlb.answer_remote();
			if (g->on_kick) {
				g->on_kick(core);
			}
		}
		static void on_fault(uint32_t core, core::sched::ThreadSlot& t, const crucible::Cause& c)
		{
			if (!g->on_fault) {
				Faults::fault(core, t, c, [] { g->faults_ended++; });
			} else if (!c.translation ||
			           Paging::fault(core, t, c.address, c.access) != core::vm::Fault::Resolved) {
				g->on_fault(core, t, c);
			}
		}
		static void schedule(uint32_t core) { g->schedule(core); }

		// The scheduler's.
		static core::sched::SchedCore& sched_core(uint32_t core) { return g->sched_cores_[core]; }
		static uint64_t started() { return g->started; }
		static uint64_t now_ns() { return core::time::ticks_to_ns(g->clock_, g->m.time_now()); }
		static void timer_arm(uint64_t ns)
		{
			g->m.timer_arm(core::time::ns_to_ticks(g->clock_, ns));
		}
		static void kick(uint32_t core) { g->m.send_ipi(uint64_t{1} << core, host::Ipi::kick); }
		static void set_current(uint32_t core, core::sched::ThreadSlot* t) { g->current[core] = t; }
		static void save(uint32_t core, core::sched::ThreadSlot& t) { g->save(core, t); }
		static void resume(uint32_t core, core::sched::ThreadSlot& t) { g->resume(core, t); }
		static bool idle(uint32_t)
		{
			g->m.idle();
			return false;
		}
		static void poll(uint32_t)
		{
			if (g->side != nullptr) {
				g->tlb.answer_remote();
			}
		}
		static kaos_core_load& load(uint32_t core)
		{
			return g->side != nullptr ? g->support->core_load[core] : g->loads[core];
		}
		static void write_exit_word(core::sched::ThreadSlot& t)
		{
			const uint32_t one = 1;
			core::object::DomainSlot& d = Threads::domain_at(t.domain);
			if (foreign(t.exit_word)) {
				if (g->side->copy(d, const_cast<uint32_t*>(&one), t.exit_word, 4, true)) {
					AddrWait::wake_all(d, t.exit_word);
				}
				return;
			}
			g->tlb.enter_space(d.space);
			(void)copy(
			    4, [&] { return g->m.user_copy_to(t.exit_word, &one, 4); },
			    [&](uint64_t va) {
				    return Vm::fault(Threads::domain_at(t.domain), va, crucible::Access::Write) ==
					       core::vm::Fault::Resolved;
			    });
			AddrWait::wake_all(Threads::domain_at(t.domain), t.exit_word);
		}

		static bool fill(uint64_t va, crucible::Access access)
		{
			return Paging::copy_fault(*g->current[World::core()], va, access);
		}
		template <class Copy, class Fill> static bool copy(uint64_t n, Copy once, Fill fill)
		{
			const auto injected = g->m.faults().user_copy_fault_at;
			for (uint64_t tries = n / 4096 + 8; tries != 0; tries--) {
				const auto at = once();
				if (!at) {
					return true;
				}
				if (at == injected || !fill(*at)) {
					return false;
				}
			}
			return false;
		}

		// The calls'.
		static obj::KoidBlock& koids(uint32_t core) { return g->koids[core]; }
		static core::wait::Buckets& wait_buckets() { return g->buckets; }
		// §4.1's hooks: the window, and what the program has outside it.
		struct Window {
			uint64_t base, end;
		};
		static Window user_window()
		{
			if (g->side != nullptr) {
				return {g->side->window_base(), g->side->window_end()};
			}
			return {crucible::layout::USER_BASE,
			        sv::user_top(g->kroot.levels) - uint64_t{2} * 4096};
		}
		static bool foreign(uint64_t va)
		{
			return g->side != nullptr &&
			       (va < g->side->window_base() || va >= g->side->window_end());
		}
		static bool foreign_word(core::object::DomainSlot& d, uint64_t va, uint32_t* out)
		{
			return foreign(va) && (out == nullptr || g->side->copy(d, out, va, 4, false));
		}
		static core::object::DomainSlot& here()
		{
			return Threads::domain_at(g->current[World::core()]->domain);
		}
		static void answered(uint64_t number, uint64_t op, crucible::Frame& f)
		{
			if (g->side != nullptr) {
				g->side->answered(number, op, crucible::frame_result(f, 0));
			}
		}
		static bool copy_in(void* k, uint64_t va, uint64_t n)
		{
			if (foreign(va)) {
				return g->side->copy(here(), k, va, n, false);
			}
			return copy(
			    n, [&] { return g->m.user_copy_from(k, va, n); },
			    [](uint64_t at) { return fill(at, crucible::Access::Read); });
		}
		static bool copy_out(uint64_t va, const void* k, uint64_t n)
		{
			if (foreign(va)) {
				return g->side->copy(here(), const_cast<void*>(k), va, n, true);
			}
			return copy(
			    n, [&] { return g->m.user_copy_to(va, k, n); },
			    [](uint64_t at) { return fill(at, crucible::Access::Write); });
		}
		static uint64_t* message_words(uint32_t pfn)
		{
			return static_cast<uint64_t*>(World::table_frame(pfn));
		}
		static void message_page_drop(uint32_t pfn) { Vm::drop_page(pfn); }
		static void ipc_end(core::sched::ThreadSlot& t)
		{
			Ipc::thread_end(t);
			if (g->side != nullptr) {
				g->side->thread_ended(t);
			}
		}
		// The hardware objects' (LLD-02.6): every physical page but the machine's RAM.
		static bool svpbmt() { return g->svpbmt; }
		static bool window_allowed(uint64_t pa, uint64_t bytes)
		{
			return (g->base_ << 12 >= pa + bytes || pa >= g->end_ << 12) &&
			       (g->kernel_owned >= pa + bytes || pa >= g->kernel_owned + 4096);
		}
		static bool console_covers(uint64_t pa, uint64_t bytes)
		{
			return g->console_at < pa + bytes && pa <= g->console_at;
		}
		static void console_yield() { g->console_yields++; }
		static void console_resume() { g->console_yields--; }
		static uint64_t lease_quiesce_ns() { return g->quiesce_ns; }
		static void platform_fb(kaos_platform_fb&) {}
		static bool system_reset_works() { return !g->srst_broken; }
		static void system_reset(uint32_t type) { g->resets.push_back(type); }
		static void clock_set(uint64_t s, uint64_t ns)
		{
			core::publish_utc<World>(*g->support, s, ns, g->m.time_now());
		}
		static void stream_over(uint64_t, bool) {}
		static bool stream_facts(uint64_t, core::hw::Reach& reach)
		{
			reach = g->reach;
			return true;
		}
		static bool stream_hidden(uint64_t device_id) { return device_id == g->noncoherent; }
		static core::intc::Status line_bind(uint32_t s, uint32_t owner, uint64_t gen,
		                                    uint32_t& core)
		{
			return g->lines.bind(s, owner, gen, core);
		}
		static core::intc::Status msi_bind(uint32_t, uint32_t, uint64_t, uint32_t&, uint32_t&,
		                                   uint64_t&)
		{
			return core::intc::Status::unsupported; // its machine is a PLIC's
		}
		static void line_ack(uint32_t s, bool open) { g->lines.ack(s, open); }
		static void line_mask(uint32_t s) { g->lines.mask(s); }
		static void line_open(uint32_t s) { g->lines.open(s); }
		static void line_kill(uint32_t s) { g->lines.kill(s); }
		static void line_unbind(uint32_t s) { g->lines.unbind(s); }
		static uint32_t log_write(uint64_t va, uint64_t n)
		{
			std::string s(n, 0);
			if (!copy_in(s.data(), va, n)) {
				return KAOS_BAD_ADDRESS;
			}
			if (g->side != nullptr) {
				g->side->wrote(s);
			} else {
				g->log += s;
			}
			return KAOS_OK;
		}
	};
	using Threads = core::sched::Threads<P>;
	using Sched = core::sched::Scheduler<P>;
	using Calls = core::Calls<P>;
	using Vm = core::vm::Vm<P>;
	using Wait = core::wait::Wait<P>;
	using AddrWait = core::wait::AddrWait<P>;
	using Ipc = core::ipc::Ipc<P>;
	using Paging = core::ipc::Paging<P>;
	using Faults = core::ipc::Faults<P>;
	using Hw = core::hw::Hw<P>;

	// What the calls on `o` synchronise on (LLD-12.2 §4.10): itself, a bell's signal, a badge's
	// endpoint.
	static uint64_t sync_koid(obj::ObjectHeader& o)
	{
		switch (obj::Kind(g->kernel.kind_of(o))) {
		case obj::Kind::doorbell: {
			const core::wait::DoorbellSlot& d = core::wait::doorbell_of(o);
			const obj::ObjectHeader& s = g->kernel.header(uint8_t(obj::Kind::signal), d.sig_index);
			return obj::generation(World::load(&s.state, sync::Order::relaxed)) == d.sig_gen
			           ? s.koid
					   : 0;
		}
		case obj::Kind::badge: {
			const core::ipc::BadgeSlot& b = core::ipc::badge_of(o);
			const obj::ObjectHeader& e = g->kernel.header(uint8_t(obj::Kind::endpoint), b.ep_index);
			return obj::generation(World::load(&e.state, sync::Order::relaxed)) == b.ep_gen ? e.koid
			                                                                                : 0;
		}
		default:
			return o.koid;
		}
	}

	// The interrupt controller's side of a Line, over the machine's model of one.
	struct Lines {
		using W = World;
		core::intc::CoreIntc& intc(uint32_t core) { return g->core_intc_[core]; }
		uint32_t self() { return World::core(); }
		uint64_t started() { return g->started; }
		uint64_t now_ns() { return P::now_ns(); }
		void lock() { World::lock(&g->line_lock_); }
		void unlock() { World::unlock(&g->line_lock_); }
		uint32_t claim() { return g->m.claim().value_or(0); }
		void line_complete(uint32_t s) { g->m.complete(s); }
		void line_mask(uint32_t s) { g->m.line_mask(s); }
		void line_unmask(uint32_t s) { g->m.line_unmask(s); }
		void line_route(uint32_t s, uint32_t core, uint16_t) { g->m.line_route(s, core); }
		void line_unroute(uint32_t, uint32_t) {}
		void bad_source(uint32_t) { g->m.halt("a source the facts do not know"); }
		void line_fired(core::intc::LineSlot& l, uint64_t stamp)
		{
			if (g->before_fired) {
				core::intc::LineSlot seen = l; // as it was before all that happens now
				g->before_fired(l);
				Hw::line_fired(seen, stamp);
				return;
			}
			Hw::line_fired(l, stamp);
		}
		// The machine's own IPIs are the kernel's here.
		void raise_ipi(uint64_t) {}
		void clear_ipi() {}
		void answer_remote() {}
		void note_kick() {}
		void stop_core() {}
	};
	static constexpr uint32_t kSources = 63;
	uint64_t kernel_owned = 0x0C00'0000, console_at = 0x1000'0000, quiesce_ns = 50'000'000;
	bool svpbmt = false;
	core::hw::Reach reach{.nwin = 1, .reserved = 0, .win = {{0, ~uint64_t{0}, 0}, {}}};
	bool srst_broken = false;     // the board's
	std::vector<uint32_t> resets; // what the firmware was asked for, and did not do
	kaos_support_page support_page{};
	kaos_support_page* support = &support_page; // or the frame that every program maps
	UserSide* side = nullptr;
	uint64_t noncoherent = ~uint64_t{0}; // the device the caches do not see
	std::atomic<int> console_yields = 0;
	std::function<void(core::intc::LineSlot&)> before_fired; // its owner read, and not yet pinned

	std::vector<core::wait::WaitBucket> bucket_memory{core::wait::kBucketsMin};
	core::wait::Buckets buckets{bucket_memory.data(), core::wait::kBucketsMin, 0x5EC2E7};

	host::HostMachine& m;

	explicit HostKernel(host::HostMachine& machine, uint32_t cores, uint32_t slots = 512)
	    : m(machine), phys{*this}, tables{*this}, tlb_platform{*this}, tlb(tlb_platform)
	{
		g = this;
		const host::Bank& bank = m.config().ram.front();
		next_ = bank.base >> 12;
		end_ = (bank.base + bank.bytes) >> 12;
		base_ = next_;
		records_ = std::vector<mem::Frame>(end_ - base_);
		(void)m.boot();
		for (uint32_t i = 0; i < obj::kArenaCount; i++) {
			const uint32_t bytes = obj::kRules[i].slot_bytes;
			memory_[i] = static_cast<std::byte*>(std::aligned_alloc(4096, size_t{slots} * bytes));
			std::memset(memory_[i], 0, size_t{slots} * bytes);
			arenas_[i].kind = uint8_t(obj::kArenaKinds[i]);
			arenas_[i].slot_bytes = bytes;
			arenas_[i].capacity = slots;
			arenas_[i].base = reinterpret_cast<uint64_t>(memory_[i]);
			kernel.arenas[arenas_[i].kind] = &arenas_[i];
		}
		kernel.reclaim = reclaim_.data();
		kernel.cores = cores;
		Threads::init();
		Vm::init();
		Wait::init();
		AddrWait::init();
		core::wait::Doorbell<P>::init();
		Hw::init();
		lines.init(kSources);
		Ipc::init();
		Paging::init();
		Faults::init();
		struct Tables {
			HostKernel& k;
			uint64_t* table(uint64_t pa) { return k.phys.table(pa); }
			uint64_t take_table() { return k.tables.take(0); }
		} kt{*this};
		const uint8_t levels = m.config().paging == host::Paging::sv48 ? 4 : 3;
		kroot = sv::KRoot{tables.take(0), levels, false};
		(void)sv::kmap(kroot, kt,
		               levels == 4 ? crucible::layout::DMAP_BASE_SV48
		                           : crucible::layout::DMAP_BASE_SV39,
		               bank.base, uint64_t{1} << 30, crucible::PTE_KERN_RW, 2);
		m.set_kernel_root(kroot.root_pa);
		tlb.init(m.config().asid_bits, cores);
		m.on_core(0, [&] {
			for (uint32_t c = 1; c < cores; c++) {
				(void)m.start_core(c, [](uint32_t) {});
			}
		});
		started = (uint64_t{1} << cores) - 1;
		for (uint32_t c = 0; c < cores; c++) {
			m.on_core(c, [&] { m.switch_space(kroot.root_pa, mm::ASID_KERNEL); });
		}
		m.set_core([](uint32_t c, const crucible::Cause& cause,
		              crucible::Frame& f) { core::enter<P>(c, cause, f); },
		           [this](uint32_t c, const crucible::Cause& cause) {
			           if (cause.kind == crucible::TrapKind::Timer) {
				           P::on_timer(c);
			           } else {
				           P::on_interrupt(c, cause);
			           }
			           schedule(c);
		           });
		frames_at_start = frames_out.load();
	}
	HostKernel(const HostKernel&) = delete;
	HostKernel& operator=(const HostKernel&) = delete;
	~HostKernel()
	{
		m.detach_hooks();
		for (std::byte* p : memory_) {
			std::free(p);
		}
		using K = core::object::Kinds<World>;
		for (auto& o : K::ops) {
			o = {};
		}
		K::domain = {};
		K::source_ends = nullptr;
		g = nullptr;
	}

	// The kernel's scheduler on every core, instead of a test's own `schedule`.
	void use_scheduler()
	{
		Sched::init();
		for (uint32_t c = 0; c < kernel.cores; c++) {
			Sched::core_init(c);
		}
		schedule = Sched::schedule;
		on_timer = Sched::on_timer;
		on_kick = Sched::on_kick;
		if (m.config().mode != host::Mode::threaded) { // there a wake may be on its way
			m.set_queue_length(Sched::queue_length);
		}
		for (uint32_t c = 0; c < kernel.cores; c++) {
			m.on_core(c, [&] { Sched::schedule(c); });
		}
	}
	std::array<kaos_core_load, 64> loads{};
	std::atomic<uint32_t> resumed_unsaved = 0; // a thread ran while another core still had it

	// ---- What a test sets ----
	std::function<void(uint32_t, core::sched::ThreadSlot&, crucible::Frame&)> on_call =
	    [](uint32_t, core::sched::ThreadSlot&, crucible::Frame& f) {
		    core::answer(f, KAOS_UNSUPPORTED);
	    };
	// Instead of the fault endpoint, for what memory cannot resolve.
	std::function<void(uint32_t, core::sched::ThreadSlot&, const crucible::Cause&)> on_fault;
	uint32_t faults_ended = 0; // domains, for a fault that nothing answers
	std::function<void(uint32_t)> schedule, on_timer, on_kick;
	std::function<void(core::object::DomainSlot&)> on_domain_empty;
	uint64_t vlenb = 32;
	std::string log; // what log_write wrote

	// ---- Frames ----
	uint64_t frame_alloc(uint64_t n = 1)
	{
		const std::scoped_lock l(frames_mu_);
		if (refuse_after == 0) {
			return 0;
		}
		refuse_after -= refuse_after > 0;
		uint64_t p;
		if (n == 1 && !free_.empty()) {
			p = free_.back();
			free_.pop_back();
		} else if (next_ + n <= end_) {
			p = next_;
			next_ += n;
		} else {
			return 0;
		}
		for (uint64_t i = 0; i < n; i++) {
			std::memset(m.phys((p + i) << 12, 4096), 0, 4096);
			m.note_frame_alloc(p + i);
		}
		frames_out += n;
		return p;
	}
	// The last frame of the RAM is a test's own from now on.
	void keep_last_frame()
	{
		const std::scoped_lock l(frames_mu_);
		end_--;
	}
	// One that was freed, inside `w`. 0: there is none.
	uint64_t reuse_within(const mem::Within& w)
	{
		const std::scoped_lock l(frames_mu_);
		const auto at = std::find_if(free_.rbegin(), free_.rend(),
		                             [&](uint64_t p) { return w.holds(p, p + 1); });
		if (refuse_after == 0 || at == free_.rend()) {
			return 0;
		}
		refuse_after -= refuse_after > 0;
		const uint64_t p = *at;
		*at = free_.back();
		free_.pop_back();
		std::memset(m.phys(p << 12, 4096), 0, 4096);
		m.note_frame_alloc(p);
		frames_out++;
		return p;
	}
	// `n` frames, a power of two and so aligned, inside `w`. What is passed over is free.
	uint64_t run_alloc(uint64_t n, const mem::Within& w)
	{
		const std::scoped_lock l(frames_mu_);
		if (refuse_after == 0) {
			return 0;
		}
		uint64_t p = (next_ + n - 1) & ~(n - 1);
		while (p + n <= end_ && !w.holds(p, p + n)) {
			p += n;
		}
		if (p + n > end_) {
			return 0;
		}
		refuse_after -= refuse_after > 0;
		for (; next_ < p; next_++) {
			free_.push_back(next_);
		}
		next_ += n;
		for (uint64_t i = 0; i < n; i++) {
			std::memset(m.phys((p + i) << 12, 4096), 0, 4096);
			m.note_frame_alloc(p + i);
		}
		frames_out += n;
		return p;
	}
	bool uncached(mem::Pfn p) const
	{
		return p >= base_ && p < end_ &&
		       mem::Meta::unpack(World::load(&records_[p - base_].link, sync::Order::relaxed))
		               .pool_of() == mem::Pool::Attr;
	}
	uint32_t loans(mem::Pfn p) const // to devices
	{
		return p >= base_ && p < end_
		           ? mem::Meta::unpack(World::load(&records_[p - base_].link, sync::Order::relaxed))
		                 .dma_loans
				   : 0;
	}
	uint32_t converted = 0; // blocks, by run_convert
	void frame_free(uint64_t pfn)
	{
		const std::scoped_lock l(frames_mu_);
		m.note_frame_free(pfn);
		if (after_free) {
			after_free();
		}
		free_.push_back(pfn);
		frames_out--;
	}
	uint64_t vec_frames() const { return (32 * vlenb + 4095) / 4096; }
	std::function<void()> after_free;
	long refuse_after = -1; // frame_alloc refuses after this many
	std::atomic<uint64_t> frames_out = 0;
	uint64_t frames_at_start = 0;

	// ---- Spaces ----
	struct Phys {
		HostKernel& k;
		uint64_t* table(uint64_t pa) { return reinterpret_cast<uint64_t*>(k.m.phys(pa, 4096)); }
	} phys;
	struct TableFrames {
		HostKernel& k;
		uint64_t take(uint32_t domain)
		{
			const uint64_t p = k.frame_alloc();
			if (p != 0) {
				P::charge_frames(domain, 1);
			}
			return p << 12;
		}
		void give(uint32_t domain, uint64_t pa)
		{
			P::charge_frames(domain, -1);
			k.frame_free(pa >> 12);
		}
	} tables;
	struct TlbPlatform {
		using W = World;
		static constexpr uint32_t ASID_BITS_MAX = 16;
		HostKernel& k;
		uint32_t self() { return World::core(); }
		mm::CoreTlb& core_tlb(uint32_t i) { return k.core_tlbs_[i]; }
		mm::ShootReq& req(uint32_t i) { return k.reqs_[i]; }
		uint64_t started() { return k.started; }
		uint64_t leave_root()
		{
			k.m.switch_space(k.kroot.root_pa, mm::ASID_KERNEL);
			return k.kroot.root_pa;
		}
		void switch_space(uint64_t root, uint16_t asid, bool join)
		{
			k.m.switch_space(root, asid);
			if (join) {
				k.m.sfence(asid, std::nullopt);
			}
		}
		void tlb_flush(uint16_t asid, const uint64_t* va, uint32_t n, bool all)
		{
			if (all) {
				k.m.sfence(asid, std::nullopt);
				return;
			}
			k.m.sfence(asid, va, n);
		}
		void tlb_flush_global(const uint64_t* va, uint32_t n, bool all)
		{
			if (all) {
				tlb_flush_all();
				return;
			}
			k.m.sfence(std::nullopt, va, n);
		}
		void tlb_flush_all() { k.m.sfence(std::nullopt, std::nullopt); }
		void icache_sync_local() {}
		void lock() { World::lock(&k.asid_lock_); }
		void unlock() { World::unlock(&k.asid_lock_); }
		void send_ipi(uint64_t targets, bool)
		{
			if (k.parallel) {
				k.m.send_ipi(targets, host::Ipi::shootdown);
			}
		}
		uint64_t wait_begin() { return 0; }
		void wait_step(uint64_t, uint64_t targets)
		{
			if (k.parallel) {
				k.tlb.answer_remote();
				std::this_thread::yield();
				return;
			}
			for (uint64_t t = targets; t != 0; t &= t - 1) { // their IPIs, on this one thread
				k.m.on_core(uint32_t(__builtin_ctzll(t)), [&] { k.tlb.answer_remote(); });
			}
		}
		void answered(uint32_t) {}
	} tlb_platform;
	mm::Tlb<TlbPlatform> tlb;
	sv::KRoot kroot{};
	uint64_t started = 1;

	void space_destroy(sv::Space& s)
	{
		sv::Gather gather;
		const uint64_t top = sv::user_top(s.levels);
		for (uint64_t va = crucible::layout::USER_BASE; va < top;) {
			const sv::StepResult r = sv::unmap(s, phys, tables, va, top - va, gather);
			tlb.finish(gather, tables, s.domain, [this](uint64_t e) { frame_free(e >> 12); });
			va = r.next;
		}
		tlb.teardown(s);
		sv::release_space(s, phys, tables);
	}
	// One zeroed page at `va`; its pfn.
	uint64_t map_page(core::object::DomainSlot& d, uint64_t va, uint8_t prot)
	{
		const uint64_t p = frame_alloc();
		if (sv::map(d.space, phys, tables, va, p << 12, 4096, prot, sv::Attr::Cached, 0, false) !=
		    sv::Status::ok) {
			frame_free(p);
			return 0;
		}
		return p;
	}

	// ---- Objects ----
	obj::Kernel<World, core::object::Kinds<World>> kernel;
	std::array<obj::KoidBlock, 64> koids{};
	std::array<core::sched::ThreadSlot*, 64> current{};
	uint32_t slots_out(obj::Kind kind) const
	{
		const obj::ArenaDesc& a = *kernel.arenas[uint8_t(kind)];
		return a.hwm - 1 - a.free_count;
	}
	void reclaim_all()
	{
		for (bool any = true; any;) { // a step may queue more, on this core's
			any = false;
			for (uint32_t c = 0; c < kernel.cores; c++) {
				// One of each, as the reclaim threads do: a teardown may wait for the others.
				bool more = kernel.reclaim_run_one(c);
				more = core::sched::Reap<P>::run_one(c, Sched::kill) || more;
				any = Hw::work() || more || any;
			}
		}
	}

	// Every device that a dead driver left running stops, and what it had comes back.
	void stop_devices()
	{
		devices_stopped();
		reclaim_all();
	}
	void devices_stopped() // the proof alone: on a core
	{
		using W = core::hw::GraphWorld<World>;
		using Q = hwlife::Quarantine<W>;
		for (const hwlife::QRecord& r : core::hw::Graph<World>::state.records) {
			hwlife::Stopped device{hwlife::Stopped::By::Device, 0};
			{ // the records are G's, and another core may be writing one
				const hwlife::Graph<W> lock;
				if (r.used == 0) {
					continue;
				}
				device.id = r.device_id;
			}
			(void)Hw::proved(device, Q::begin(core::hw::Graph<World>::ledger(), device));
		}
	}

	// The cores in parallel until `done`; outside this, one thread is all of them.
	bool run_threaded(const std::function<bool()>& done, uint64_t limit = 10'000'000)
	{
		parallel = true;
		const bool ok = m.run_threaded(done, limit);
		parallel = false;
		return ok;
	}
	bool parallel = false;

	// Runs `t` on `core`: what exit_to_user does (LLD-01.2 §4.4), over the machine.
	void resume(uint32_t core, core::sched::ThreadSlot& t)
	{
		current[core] = &t;
		for (uint32_t c = 0; c < kernel.cores; c++) {
			resumed_unsaved += c != core && loaded_[c].load() == &t;
		}
		loaded_[core] = &t;
		Threads::set_state(t, core::sched::State::Running);
		sv::Space& s = Threads::domain_at(t.domain).space;
		if (core_tlbs_[core].loaded_space != reinterpret_cast<uint64_t>(&s)) {
			tlb.switch_to(s);
		}
		tlb.answer_remote();
		m.resume_user(core, Threads::saved(t).frame);
	}

	void save(uint32_t core, core::sched::ThreadSlot& t)
	{
		for (int i = 0; slow_save && i < 50; i++) {
			std::this_thread::yield();
		}
		core::sched::ThreadSlot* mine = &t;
		loaded_[core].compare_exchange_strong(mine, nullptr);
	}
	bool slow_save = false;

	static inline HostKernel* g = nullptr;

  private:
	std::array<std::atomic<core::sched::ThreadSlot*>, 64> loaded_{}; // whose registers a core has
	std::array<core::sched::SchedCore, 64> sched_cores_{};
	core::time::Clock clock_ = core::time::clock_for(m.config().timebase_hz);
	std::mutex frames_mu_;
	std::vector<uint64_t> free_;
	uint64_t next_ = 0, end_ = 0, base_ = 0;
	std::vector<mem::Frame> records_;
	uint64_t asid_lock_ = 0;
	std::array<mm::CoreTlb, 64> core_tlbs_{};
	std::array<mm::ShootReq, 64> reqs_{};
	std::array<obj::ArenaDesc, obj::kArenaCount> arenas_{};
	std::array<std::byte*, obj::kArenaCount> memory_{};
	std::array<obj::ReclaimQueue, 64> reclaim_{};
	std::array<core::intc::CoreIntc, 64> core_intc_{};
	std::array<core::intc::LineSlot, kSources + 1> line_slots_{};
	uint64_t line_lock_ = 0;
	Lines line_platform_;

  public:
	core::intc::Intc<Lines> lines{line_platform_, line_slots_.data()};
};
static_assert(core::EntryPlatform<HostKernel::P> && core::CallPlatform<HostKernel::P>);

} // namespace kaos::hosttest
