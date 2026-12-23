// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.6 §8.2's H-3 to H-6, on the kernel's own leases, Intc, Vm and Tlb.
//
// hw.line: a level line of a PLIC, its device and its holder: nothing the device wants is lost.
// hw.line.reuse: a line ends as its interrupt is taken, and others are made where it was.
// hw.window: a lease ends as a core loads through its window.
// hw.window.map: a lease ends as its window is mapped.
// hw.attach: a page is lent to a device as its memory is cut to nothing.
// hw.attach.sever: a page is lent as the stream's lease ends.
// hw.lease-end: DONE, END and the deadline, all at once.
//
// Lease 1 has what the scenario is about; handles are in domain 1's table.
#include "../mm/machine.hpp"
#include "../wait/kit.hpp"
#include "hw/lease.hpp"
#include "intc/intc.hpp"

// Every device here is coherent.
namespace kaos::crucible::cache {
const CacheFacts& facts()
{
	static const CacheFacts f{};
	return f;
}
void flush(const void*, u64)
{
}
void record(Op, std::uintptr_t)
{
}
} // namespace kaos::crucible::cache

namespace {

using namespace kaos::model::kit;
namespace hw = kaos::core::hw;
namespace intc = kaos::core::intc;
namespace machine = kaos::model::machine;
namespace mem = kaos::mem;
namespace vm = kaos::core::vm;
namespace sv = kaos::crucible::sv;
using kaos::model::Case;
using kaos::object::Status;
using machine::kPage;
using mem::Pfn;
using K = obj::Kind;

constexpr uint64_t kVa = kaos::crucible::layout::USER_BASE + 0x100000, kOut = 0x5000,
                   kDevice = 0x1000'0000; // its registers; the console's too
constexpr int kIrq = int(kKicks);         // the interrupt core's counter
constexpr uint32_t kSources = 2;

// ---- The machine -------------------------------------------------------------------------------

struct alignas(4096) Bodies {
	std::array<std::byte, 4096> lease, window, line, stream, memory;
};
Bodies g_bodies;
struct Body {
	K kind{};
	std::byte* at = nullptr;
	uint32_t bytes = 0;
	obj::ArenaDesc desc{};
};
std::array<Body, 5> g_more{{
    {K::lease, g_bodies.lease.data(), sizeof(hw::LeaseSlot), {}},
    {K::window, g_bodies.window.data(), sizeof(hw::WindowSlot), {}},
    {K::line, g_bodies.line.data(), sizeof(hw::LineObject), {}},
    {K::stream, g_bodies.stream.data(), sizeof(hw::StreamSlot), {}},
    {K::memory, g_bodies.memory.data(), sizeof(vm::MemorySlot), {}},
}};

// A PLIC of one core. Its registers are plain: each access is one step, and what it reads tells the
// checker which came before it.
struct Source {
	bool level, pending, masked, claimed;
	uint32_t wants; // the device's, until its holder has seen to them
};
struct Plic {
	std::array<Source, kSources + 1> of;
	uint64_t accesses; // in the model
	uint64_t line_lock;
	std::array<intc::LineSlot, kSources + 1> slots;
	intc::CoreIntc core;
};
Plic g_plic;

struct Facts {
	uint32_t resumes;  // the console given back, so CLEAR announced
	const char* early; // what must be over by then, if it is not
	bool armed;        // the lease's deadline
	void (*expire)(obj::ObjectHeader&);
	uint64_t device_at; // the lent page's address
	bool (*over)();     // is it?
};
Facts g_facts;

template <class W> Source& source(uint32_t s)
{
	ck::observe(W::fetch_add(&g_plic.accesses, 1, Order::acq_rel));
	return g_plic.of[s];
}
void poke(const Source& s)
{
	if (s.pending && !s.masked && !s.claimed) {
		ck::kernel_add(kIrq);
	}
}
// The device wants something: its line goes up, or stays there.
template <class W> void raise(uint32_t s)
{
	Source& x = source<W>(s);
	x.wants++;
	x.level = true;
	x.pending = x.pending || !x.claimed;
	poke(x);
}
// Its holder sees to it: the line goes down.
template <class W> uint32_t serve(uint32_t s)
{
	Source& x = source<W>(s);
	x.level = false;
	ck::observe(x.wants);
	return std::exchange(x.wants, 0);
}

struct Broken {
	hw::HwFlaws hw{};
	mem::UnitFlaws units{};
};
template <Broken F> struct HwWorld : World<Flaws{}> {
	static constexpr hw::HwFlaws hw_flaws = F.hw;
	static constexpr mem::UnitFlaws unit_flaws = F.units;
	static uint64_t table_frame_alloc() { return machine::frame_take(); }
	static void* table_frame(uint64_t pfn) { return machine::frame_at(pfn); }
	static void table_frame_free(uint64_t pfn) { machine::frame_give(pfn); }
	static void table_frame_charge(uint32_t, std::int64_t) {}
};

template <class P> struct Timed : Mini<P> {
	static void register_timer(sched::TimerClass c, sched::TimerOps ops)
	{
		if (c == sched::TimerClass::Lease) {
			g_facts.expire = ops.expire;
		}
	}
	static void register_work(sched::WorkOps) {}
	// Under the lease's lock.
	static void ktimer_arm(sched::TimerClass, obj::ObjectHeader&, uint64_t)
	{
		g_facts.armed = true;
	}
	static bool ktimer_cancel(sched::TimerClass, obj::ObjectHeader&)
	{
		return std::exchange(g_facts.armed, false);
	}
};

template <class M, bool kUserCores> struct HwPlatform : Platform<M> {
	using W = M;
	using F = machine::FrameWorld<M>;

	static machine::Phys& phys() { return machine::g_phys; }
	static machine::Tables& tables() { return machine::g_tables; }
	static bool svpbmt() { return false; }
	static auto& tlb()
	{
		if constexpr (kUserCores) {
			static machine::Cores<W> cores;
			static machine::mm::Tlb<machine::Cores<W>> tlb{cores};
			cores.tlb = &tlb;
			return tlb;
		} else {
			return machine::g_no_tlb;
		}
	}
	static bool copy_out(uint64_t va, const void* from, uint64_t n)
	{
		if (va == kOut) {
			std::memcpy(&g_facts.device_at, from, sizeof(g_facts.device_at));
			return true;
		}
		return Platform<M>::copy_out(va, from, n);
	}

	static bool window_allowed(uint64_t, uint64_t) { return true; }
	static bool console_covers(uint64_t, uint64_t) { return true; }
	static void console_yield() {}
	static void console_resume() // in the same step as the last thing a CLEAR waits for
	{
		g_facts.resumes++;
		ck::expect(g_facts.over == nullptr || g_facts.over(), g_facts.early);
	}
	static uint64_t lease_quiesce_ns() { return 1000; }
	static void platform_fb(kaos_platform_fb&) {}
	static void stream_over(uint64_t, bool) {}
	static bool stream_facts(uint64_t, hw::Reach& r)
	{
		r = {.nwin = 1, .reserved = 0, .win = {{0, ~uint64_t{0}, 0}, {}}};
		return true;
	}
	static bool stream_hidden(uint64_t) { return false; }
	static bool system_reset_works() { return false; }
	static void system_reset(uint32_t) {}
	static void clock_set(uint64_t, uint64_t) {}

	struct Lines {
		using W = M;
		intc::CoreIntc& intc(uint32_t) { return g_plic.core; }
		uint32_t self() { return 0; }
		uint64_t started() { return 1; }
		uint64_t now_ns() { return g_now; }
		void lock() { W::lock(&g_plic.line_lock); }
		void unlock() { W::unlock(&g_plic.line_lock); }
		uint32_t claim()
		{
			(void)source<W>(0);
			for (uint32_t s = 1; s <= kSources; s++) {
				Source& x = g_plic.of[s];
				if (x.pending && !x.masked && !x.claimed) {
					x.pending = false;
					x.claimed = true;
					return s;
				}
			}
			return 0;
		}
		void line_complete(uint32_t s)
		{
			Source& x = source<W>(s);
			x.claimed = false;
			x.pending = x.level;
			poke(x);
		}
		void line_mask(uint32_t s) { source<W>(s).masked = true; }
		void line_unmask(uint32_t s)
		{
			Source& x = source<W>(s);
			x.masked = false;
			poke(x);
		}
		void line_route(uint32_t, uint32_t, uint16_t) {}
		void line_unroute(uint32_t, uint32_t) {}
		void line_fired(intc::LineSlot& l, uint64_t stamp)
		{
			ck::observe(uint64_t{l.owner} << 8 | l.state); // plain, and as they are now
			hw::Hw<HwPlatform, Timed<HwPlatform>>::line_fired(l, stamp);
		}
		void bad_source(uint32_t) { ck::expect(false, "a source that is none"); }
		void raise_ipi(uint64_t) {}
		void clear_ipi() {}
		void answer_remote() {}
		void note_kick() {}
		void stop_core() {}
	};
	static intc::Intc<Lines>& lines()
	{
		static Lines p;
		static intc::Intc<Lines> i(p, g_plic.slots.data());
		return i;
	}
	static intc::Status line_bind(uint32_t s, uint32_t owner, uint64_t gen, uint32_t& core)
	{
		return lines().bind(s, owner, gen, core);
	}
	static intc::Status msi_bind(uint32_t, uint32_t, uint64_t, uint32_t&, uint32_t&, uint64_t&)
	{
		return intc::Status::unsupported;
	}
	static void line_ack(uint32_t s, bool open) { lines().ack(s, open); }
	static void line_mask(uint32_t s) { lines().mask(s); }
	static void line_open(uint32_t s) { lines().open(s); }
	static void line_kill(uint32_t s) { lines().kill(s); }
	static void line_unbind(uint32_t s) { lines().unbind(s); }
};
template <class W> using Quiet = HwPlatform<W, false>;
template <class W> using Running = HwPlatform<W, true>;

// ---- What the scenarios are made of ------------------------------------------------------------

template <class W, template <class> class Plat = Quiet> struct Bench : Kit<W, Timed, Plat> {
	using T = Kit<W, Timed, Plat>;
	using P = typename T::P;
	using Hw = hw::Hw<P, Timed<P>>;
	using Vm = vm::Vm<P>;
	using Name = typename T::Name;
	using Pinned = typename T::Pinned;

	static obj::ObjectHeader& at(K kind, uint32_t i) { return T::k().header(uint8_t(kind), i); }
	static hw::LeaseSlot& lease() { return hw::lease_of(at(K::lease, 1)); }
	static hw::LineObject& line(uint32_t i) { return hw::line_of(at(K::line, i)); }
	static vm::MemorySlot& memory() { return vm::memory_of(at(K::memory, 1)); }

	static void begin()
	{
		std::memset(&machine::g_ram, 0, sizeof(machine::g_ram));
		machine::g_records = {};
		machine::g_freed = {};
		machine::g_next = 1;
		machine::g_hw = {};
		machine::g_tlbs = {};
		machine::g_reqs = {};
		machine::g_seen = {};
		machine::g_asid_lock = 0;
		machine::g_setup_core = 0;
		machine::g_core_event = int(kKicks);
		std::memset(&g_bodies, 0, sizeof(g_bodies));
		g_plic = {};
		g_facts = {};
		g_facts.early = "";
		T::reset();
		for (Body& b : g_more) {
			b.desc = {};
			b.desc.kind = uint8_t(b.kind);
			b.desc.slot_bytes = b.bytes;
			b.desc.capacity = 4096 / b.bytes < 4 ? 4096 / b.bytes : 4;
			b.desc.base = reinterpret_cast<uint64_t>(b.at);
			T::k().arenas[b.desc.kind] = &b.desc;
			for (uint32_t i = 1; i < b.desc.capacity; i++) {
				g_locks.add(&at(b.kind, i).lock);
			}
		}
		g_locks.add(&domain(1).space_lock);
		g_locks.add(&hw::Graph<W>::state.lock);
		g_locks.add(&hw::Work<P>::list.lock);
		Vm::init();
		Hw::init();
		P::lines().init(kSources);
		for (Source& s : g_plic.of) {
			s.masked = true;
		}
		uint64_t h = 0;
		ck::expect(Hw::root(0, 0, T::table(), h) == Status::ok, "no lease");
	}
	static Name name(uint64_t h)
	{
		obj::Resolved r{};
		(void)obj::resolve<W>(T::table(), h, 0, 0, r);
		return {K(r.kind), r.index, r.gen};
	}
	static bool lease_pin(Pinned& p) { return T::pin({K::lease, 1, 1}, p); }
	// The reclaim thread's part, the work queue's with it.
	static void reap()
	{
		do {
			T::reap();
		} while (Hw::work());
	}
	// `make(lease, handle)`, which must work.
	template <class Fn> static Name derive(Fn&& make)
	{
		Pinned l;
		uint64_t h = 0;
		const bool ok = lease_pin(l);
		l.rights = Hw::kLeaseRights;
		ck::expect(ok && make(l, h) == KAOS_OK, "not made");
		return name(h);
	}
	static uint32_t new_line(uint32_t s, uint64_t& h)
	{
		Pinned l;
		return lease_pin(l) ? Hw::line(self(), 0, l, s, T::table(), h) : uint32_t{KAOS_REVOKED};
	}
	static Name new_window()
	{
		return derive([](Pinned& l, uint64_t& h) {
			return Hw::window(0, 0, l, kDevice, 1, 0, T::table(), h);
		});
	}
	static void new_space()
	{
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		(void)T::k().make(
		    uint8_t(K::domain), 0, [](obj::ObjectHeader&) {}, 0, g_koids[0], 1, o, gen);
		const sv::KRoot kernel{machine::g_tables.take(0), 3, false};
		(void)sv::space_init(domain(1).space, machine::g_phys, machine::g_tables, kernel, 0);
	}
	static bool mapped() { return sv::translate(domain(1).space, machine::g_phys, kVa).ok; }
	// The window at kVa. `pinned`: for as long as it takes.
	static void map(const Name& w, bool pinned = true)
	{
		Pinned p, forged;
		uint64_t va = 0, to = kVa;
		bool prefill = false;
		if (!T::pin(w, p)) {
			return;
		}
		p.rights = Hw::kWindowRights;
		ck::expect(Vm::map(domain(1), p, 0, 1, kVa, true, KAOS_PROT_READ, va, prefill) == KAOS_OK,
		           "a map failed");
		if (!pinned) {
			alignas(Pinned) std::array<std::byte, sizeof(Pinned)> raw{}; // never destroyed
			Pinned* const q = std::construct_at(reinterpret_cast<Pinned*>(raw.data()), nullptr,
			                                    p.obj, p.gen, p.rights, p.kind);
			p.reset();
			T::reap();
			(void)Vm::map_fill(domain(1), *q, to, kVa + kPage);
			return;
		}
		(void)Vm::map_fill(domain(1), p, to, kVa + kPage);
	}
	// Ends the lease as its holder does, and does this core's part of the rest.
	static void done()
	{
		Pinned l;
		ck::expect(lease_pin(l), "the lease went by itself");
		(void)Hw::done(l);
		l.reset();
		reap();
	}
	// The interrupt core, until it is told that nothing more comes.
	static void interrupts()
	{
		for (;;) {
			const std::int64_t seen = ck::kernel_load(kIrq);
			P::lines().take_lines();
			T::reap();
			if (seen >= kQuit) {
				return;
			}
			ck::kernel_wait_above(kIrq, seen);
		}
	}
};

Model hardware(const char* name, std::initializer_list<std::pair<K, uint32_t>> more,
               const Kinds& kinds = {})
{
	Model m = model(name, kinds);
	m.preemption_bound = kFullBound;
	m.regions.push_back(words(machine::g_records, sizeof(machine::g_records), "frames"));
	m.regions.push_back(words(g_plic.accesses, 8, "plic"));
	m.regions.push_back(words(g_plic.line_lock, 8, "lines"));
	for (uint32_t c = 0; c < 3; c++) {
		m.regions.push_back(words(g_reclaim[c].lock, 8, "reclaim"));
	}
	for (const auto& [kind, n] : more) {
		for (Body& b : g_more) {
			for (uint32_t i = 1; b.kind == kind && i <= n; i++) {
				m.regions.push_back(
				    words(*(b.at + std::size_t{i} * b.bytes), sizeof(obj::ObjectHeader), "object"));
			}
			if (b.kind == kind) {
				m.regions.push_back(words(b.desc.lock, 8, "arena"));
			}
		}
	}
	return m;
}

template <class T> Why cleared(std::span<const bool> done)
{
	if (Why y = unfinished(done)) {
		return y;
	}
	return T::Hw::state(T::lease()) == hw::LeaseState::Clear ? Why{} : Why{"it is not Clear"};
}

// ---- H-3 ---------------------------------------------------------------------------------------

constexpr uint32_t kWants = 2;

template <class W> Result line()
{
	using T = Bench<W>;
	static typename T::Name n, set;
	static uint32_t served;
	Model m = hardware("hw.line", {{K::lease, 1}, {K::line, 1}},
	                   {{K::wait_set, 1}, {K::registration, 1}});
	m.reset = [] {
		T::begin();
		served = 0;
		n = T::derive([](auto& l, uint64_t& h) { return T::Hw::line(0, 0, l, 1, T::table(), h); });
		set = T::make(K::wait_set);
		ck::expect(T::watch(set, n, KAOS_WS_FIRED, 1) == KAOS_OK, "no watch");
	};
	m.threads = {T::interrupts,
	             [] {
		             while (served < kWants) {
			             uint64_t status = 0;
			             (void)T::gather(set, sched::kNever, status);
			             served += serve<W>(1);
			             typename T::Pinned p;
			             ck::expect(status == KAOS_OK && T::pin(n, p) && T::Hw::ack(p) == KAOS_OK,
						            "the holder cannot go on");
		             }
		             ck::kernel_add(kIrq, kQuit);
	             },
	             [] {
		             for (uint32_t i = 0; i < kWants; i++) {
			             raise<W>(1);
		             }
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (!done[1]) {
			return "an interrupt is lost";
		}
		if (Why y = unfinished(done)) {
			return y;
		}
		// Fired once more after the last look at it, perhaps: whoever looks now must see that.
		const bool fired = intc::line_state(g_plic.slots[1]) == intc::LineState::Fired;
		if (fired != ((T::line(1).st & hw::kLineDelivered) != 0)) {
			return "a delivery was taken back unseen";
		}
		const uint64_t count = T::line(1).count;
		return count >= 1 && count <= g_plic.core.claims ? Why{} : Why{"a miscounted delivery"};
	};
	return ck::check(m);
}

template <class W> Result line_reuse()
{
	using T = Bench<W>;
	static typename T::Name first;
	static uint64_t other, again;
	Model m = hardware("hw.line.reuse", {{K::lease, 1}, {K::line, 3}});
	m.reset = [] {
		T::begin();
		other = again = 0;
		first =
		    T::derive([](auto& l, uint64_t& h) { return T::Hw::line(0, 0, l, 1, T::table(), h); });
		g_plic.of[1].level = g_plic.of[1].pending = true; // and it stays up
	};
	m.threads = {T::interrupts, [] {
		             typename T::Pinned p;
		             ck::expect(T::pin(first, p), "a line went by itself");
		             T::k().destroy(T::line(1).header, first.gen);
		             const uint64_t told = T::line(1).count;
		             ck::observe(told);
		             ck::step("after the kill");
		             ck::expect(T::line(1).count == told, "a delivery after the kill");
		             p.reset();
		             T::reap();
		             (void)T::new_line(2, other);
		             (void)T::new_line(1, again);
		             ck::kernel_add(kIrq, kQuit);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		if (other == 0 || T::line(T::name(other).index).count != 0) {
			return "a line was told of another's interrupt";
		}
		return again == 0 || T::line(T::name(again).index).count == 1
		           ? Why{}
				   : Why{"the next line of the source is dead"};
	};
	return ck::check(m);
}

// ---- H-4 ---------------------------------------------------------------------------------------

constexpr const char* kAfter = "an access after CLEAR";

template <class W> Result window()
{
	using T = Bench<W, Running>;
	Model m = hardware("hw.window", {{K::lease, 1}, {K::window, 1}}, {{K::domain, 1}});
	static typename T::Name w;
	auto& tlb = T::P::tlb();
	m.regions.push_back(words(domain(1).space, 24, "space"));
	m.regions.push_back(words(tlb, sizeof(tlb), "tlb"));
	m.regions.push_back(words(machine::g_asid_lock, 8, "asid"));
	for (uint32_t i = 0; i < machine::kCores; i++) {
		m.regions.push_back(words(machine::g_tlbs[i], 24, "core"));
		m.regions.push_back(words(machine::g_reqs[i], 8, "request"));
	}
	m.reset = [&tlb] {
		static machine::Cores<W> cores;
		cores.tlb = &tlb;
		std::construct_at(&tlb, cores); // the checker clears the regions first
		T::begin();
		tlb.init(3, machine::kCores);
		T::new_space();
		w = T::new_window();
		T::map(w);
		machine::g_setup_core = 1;
		tlb.switch_to(domain(1).space);
		machine::g_setup_core = 0;
	};
	m.threads = {[] {
		             T::done();
		             ck::kernel_add(machine::g_core_event + 1, kQuit);
	             },
	             [&tlb] {
		             machine::Hw& core = machine::g_hw[1];
		             for (;;) {
			             const bool last = machine::g_seen[1] >= kQuit;
			             for (uint32_t i = 0; i < 2; i++) { // a load, before an answer and after
				             ck::step("walk");
				             const bool there = core.leaf || T::mapped();
				             ck::observe(there);
				             core.leaf = there;
				             if (there) {
					             ck::step("use");
					             const bool clear =
					                 T::Hw::state(T::lease()) == hw::LeaseState::Clear;
					             ck::observe(clear);
					             ck::expect(!clear, kAfter);
				             }
				             if (i == 0) {
					             tlb.answer_remote();
				             }
			             }
			             if (last) {
				             return;
			             }
			             machine::wait_event();
		             }
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) {
		return cleared<T>(done);
	};
	return ck::check(m);
}

template <class W, bool kPinned = true> Result window_map()
{
	using T = Bench<W>;
	static typename T::Name w;
	Model m = hardware("hw.window.map", {{K::lease, 1}, {K::window, 1}}, {{K::domain, 1}});
	m.reset = [] {
		T::begin();
		T::new_space();
		w = T::new_window();
	};
	m.threads = {T::done, [] {
		             T::map(w, kPinned);
		             T::reap();
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = cleared<T>(done)) {
			return y;
		}
		return T::mapped() ? Why{"a mapping outlived its lease"} : Why{};
	};
	return ck::check(m);
}

// ---- H-5 ---------------------------------------------------------------------------------------

template <class T> struct Loan {
	static inline typename T::Name stream, memory;

	static void reset()
	{
		T::begin();
		stream = T::derive(
		    [](auto& l, uint64_t& h) { return T::Hw::stream(0, 0, l, 7, T::table(), h); });
		vm::ObjRef r{};
		(void)T::Vm::create(0, 1, KAOS_MEM_RESIZABLE, 1, g_koids[0], r);
		memory = {K::memory, r.index, r.gen};
	}
	// Lends page 0, has the device write to it, and takes it back.
	static void lend()
	{
		ThreadSlot& t = thread(self() + 1);
		typename T::Pinned s, m;
		if (!T::pin(stream, s) || !T::pin(memory, m)) {
			return;
		}
		const kaos_attach_req q{
		    .memory = 0, .first_page = 0, .page_count = 1, .direction = 3, .reserved = 0};
		uint64_t id = 0;
		uint32_t r = vm::kAgain;
		while (r == vm::kAgain) {
			r = T::Hw::attach(t, s, q, m, kOut, id);
		}
		ck::observe(r);
		if (r != KAOS_OK) {
			T::Hw::step_abandon(t);
			return;
		}
		for (uint32_t i = 0; i < 2; i++) {
			ck::step("the device writes");
			const bool freed = machine::g_freed[g_facts.device_at / kPage];
			ck::observe(freed);
			ck::expect(!freed, "a device wrote to a page that is not lent");
		}
		r = vm::kAgain;
		while (r == vm::kAgain) {
			r = T::Hw::detach(t, s, id);
		}
		ck::expect(r == KAOS_OK || r == KAOS_REVOKED, "a detach failed");
	}
	// Every frame that has no count is free, and nothing is on loan.
	static Why balanced()
	{
		if (T::memory().loaned != 0) {
			return "a loan is left";
		}
		for (Pfn p = 1; p < machine::g_next; p++) {
			const mem::Meta x = mem::Meta::unpack(ck::peek(&machine::g_records[p].link));
			if (x.dma_loans != 0) {
				return "a frame is on loan to nobody";
			}
		}
		return std::nullopt;
	}
};

template <class W> Result attach()
{
	using T = Bench<W>;
	using L = Loan<T>;
	Model m = hardware("hw.attach", {{K::lease, 1}, {K::stream, 1}, {K::memory, 1}});
	m.reset = L::reset;
	m.threads = {[] {
		             L::lend();
		             T::reap();
	             },
	             [] {
		             uint64_t old = 0;
		             uint32_t s = vm::kAgain;
		             for (bool mine = false; s == vm::kAgain; mine = true) {
			             s = T::Vm::resize(T::memory(), 0, mine, old);
		             }
		             ck::expect(s == KAOS_OK, "a shrink failed");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		if (T::memory().resident != 0 || T::memory().size != 0) {
			return "the memory has a page yet";
		}
		if (g_facts.device_at != 0 && !machine::g_freed[g_facts.device_at / kPage]) {
			return "the page was not freed";
		}
		return L::balanced();
	};
	return ck::check(m);
}

template <class W> Result attach_sever()
{
	using T = Bench<W>;
	using L = Loan<T>;
	Model m = hardware("hw.attach.sever", {{K::lease, 1}, {K::stream, 1}, {K::memory, 1}});
	m.reset = [] {
		L::reset();
		T::lease().flags |= hw::kLeaseConsole; // to be told of CLEAR
		g_facts.early = "CLEAR with a page on loan";
		g_facts.over = [] { return T::memory().loaned == 0; };
	};
	m.threads = {[] {
		             L::lend();
		             T::reap();
	             },
	             T::done};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = cleared<T>(done)) {
			return y;
		}
		return L::balanced();
	};
	return ck::check(m);
}

// ---- H-6 ---------------------------------------------------------------------------------------

template <class W> Result lease_end()
{
	using T = Bench<W>;
	Model m = hardware("hw.lease-end", {{K::lease, 1}, {K::line, 1}});
	m.reset = [] {
		T::begin();
		(void)T::derive(
		    [](auto& l, uint64_t& h) { return T::Hw::line(0, 0, l, 1, T::table(), h); });
		T::lease().flags |= hw::kLeaseConsole;
		g_facts.early = "CLEAR before its line's end";
		g_facts.over = [] { return intc::line_state(g_plic.slots[1]) == intc::LineState::Free; };
	};
	m.threads = {T::done,
	             [] {
		             typename T::Pinned l;
		             ck::expect(T::lease_pin(l), "the lease went by itself");
		             for (uint32_t i = 0; i < 2; i++) {
			             const auto before = T::Hw::state(T::lease());
			             ck::observe(uint64_t(before));
			             const uint32_t s = T::Hw::end(l, 0);
			             const auto after = T::Hw::state(T::lease());
			             ck::observe(uint64_t(after));
			             ck::expect(after >= before, "a state gone back to");
			             ck::expect(s == KAOS_BUSY ? i == 0 : after >= hw::LeaseState::Severing,
						            "an END that did nothing");
		             }
		             l.reset();
		             T::reap();
	             },
	             [] {
		             typename T::Pinned l;
		             ck::expect(T::lease_pin(l), "the lease went by itself");
		             ck::step("time passes");
		             const bool due = std::exchange(g_facts.armed, false);
		             ck::observe(due);
		             if (due) {
			             g_facts.expire(*l.obj);
		             }
		             l.reset();
		             T::reap();
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = cleared<T>(done)) {
			return y;
		}
		const unsigned why =
		    T::lease().flags & (unsigned{hw::kLeaseDone} | hw::kLeaseGone | hw::kLeaseForced);
		if (__builtin_popcount(why) != 1) {
			return "severed twice";
		}
		return g_facts.resumes == 1 ? Why{} : Why{"CLEAR was not announced once"};
	};
	return ck::check(m);
}

// A divided lease and its child, which end at once, the child twice.
template <class W> Result lease_tree()
{
	using T = Bench<W>;
	static typename T::Name child;
	Model m = hardware("hw.lease-end.child", {{K::lease, 2}, {K::line, 1}});
	m.reset = [] {
		T::begin();
		kaos_lease_spec s{};
		s.wires[0] = {1, 1};
		child = T::derive(
		    [&](auto& l, uint64_t& h) { return T::Hw::divide(0, 0, l, s, 0, T::table(), h); });
		typename T::Pinned c;
		uint64_t h = 0;
		ck::expect(T::pin(child, c) && T::Hw::line(0, 0, c, 1, T::table(), h) == KAOS_OK,
		           "no line");
		T::lease().flags |= hw::kLeaseConsole;
		g_facts.early = "CLEAR before its child";
		g_facts.over = [] {
			return T::Hw::state(hw::lease_of(T::at(K::lease, 2))) == hw::LeaseState::Clear &&
			       intc::line_state(g_plic.slots[1]) == intc::LineState::Free;
		};
	};
	m.threads = {T::done,
	             [] {
		             typename T::Pinned c;
		             ck::expect(T::pin(child, c), "the child went by itself");
		             (void)T::Hw::done(c);
		             c.reset();
		             T::reap();
	             },
	             [] {
		             typename T::Pinned l;
		             ck::expect(T::lease_pin(l), "the lease went by itself");
		             (void)T::Hw::end(l, 0);
		             l.reset();
		             T::reap();
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = cleared<T>(done)) {
			return y;
		}
		if (T::lease().children != 0 || T::lease().first_child != 0) {
			return "a child that is over is still there";
		}
		if (T::lease().work.at != uint8_t(hw::WorkAt::Idle)) {
			return "work is left";
		}
		return g_facts.resumes == 1 ? Why{} : Why{"CLEAR was not announced once"};
	};
	return ck::check(m);
}

using Sound = HwWorld<Broken{}>;
using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"hw.line", E::pass, line<Sound>, nullptr, true},
    {"hw.line.flaw.ack-unmasks", E::flaw, line<HwWorld<Broken{.hw = {.ack_unmasks = true}}>>,
	 "taken back unseen"},
    {"hw.line.reuse", E::pass, line_reuse<Sound>, nullptr, true},
    {"hw.line.reuse.flaw.fire-unpinned", E::flaw,
	 line_reuse<HwWorld<Broken{.hw = {.fire_unpinned = true}}>>, "another's interrupt"},
    {"hw.window", E::pass, window<Sound>, nullptr, true},
    {"hw.window.flaw.clear-early", E::flaw, window<HwWorld<Broken{.hw = {.clear_early = true}}>>,
	 kAfter},
    {"hw.window.map", E::pass, window_map<Sound>, nullptr, true},
    {"hw.window.map.flaw.unpinned", E::flaw, window_map<Sound, false>,
	 "a mapping outlived its lease"},
    {"hw.attach", E::pass, attach<Sound>, nullptr, true},
    {"hw.attach.flaw.loan-unheld", E::flaw, attach<HwWorld<Broken{.units = {.loan_unheld = true}}>>,
	 "a frame used after its free"},
    {"hw.attach.sever", E::pass, attach_sever<Sound>, nullptr, true},
    {"hw.attach.sever.flaw.clear-early", E::flaw,
	 attach_sever<HwWorld<Broken{.hw = {.clear_early = true}}>>, "CLEAR with a page on loan"},
    {"hw.lease-end", E::pass, lease_end<Sound>, nullptr, true},
    {"hw.lease-end.flaw.sever-twice", E::flaw,
	 lease_end<HwWorld<Broken{.hw = {.sever_twice = true}}>>, "severed twice"},
    {"hw.lease-end.child", E::pass, lease_tree<Sound>, nullptr, true},
    {"hw.lease-end.child.flaw.parent-first", E::flaw,
	 lease_tree<HwWorld<Broken{.hw = {.parent_first = true}}>>, "CLEAR before its child"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("hw: an exception ended the run\n", stderr);
		return 2;
	}
}
