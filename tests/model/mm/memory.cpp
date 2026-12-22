// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.4 §8.2's M-8 to M-10, on the kernel's own Vm, object kernel and page tables.
//
// mm.m8: a shrink against a fault in one domain and a new mapping with a fault in another; and
// against an unmap of the mapping its walk comes to next. When RESIZE returns, no domain has an
// entry for a page above the new end.
// mm.m9: core 0 unmaps a page of the space core 1 runs in, on the kernel's Tlb. The memory is
// destroyed already, so the entry has the last unit: the frame is not free while core 1's TLB
// has it.
// mm.m10: SUPPLY against a fault and the destruction of the memory; and against a shrink.
//
// The model's words are the locks, the object headers, the frames' counts and, for m9, the TLB
// side's. What the locks cover (bodies, records, indexes, page tables) is plain: it follows from
// their order. A frame is never used again, so any later use of it is an error.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mm/tlb.hpp>
#include <object/domain.hpp>
#include <object/kinds.hpp>
#include <vm/vm.hpp>

namespace {

namespace ck = kaos::check;
namespace mem = kaos::mem;
namespace mm = kaos::core::mm;
namespace obj = kaos::object;
namespace sv = kaos::crucible::sv;
namespace vm = kaos::core::vm;
using ck::CheckedWorld;
using ck::Model;
using ck::Region;
using ck::Result;
using kaos::core::object::DomainSlot;
using kaos::crucible::Access;
using kaos::model::Case;
using kaos::sync::Order;
using mem::Pfn;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;
using vm::MemorySlot;

constexpr uint32_t kFrames = 40, kSlots = 4, kCores = 2; // slot 0 is never issued
constexpr uint64_t kPage = mem::kPageSize, kVa = kaos::crucible::layout::USER_BASE + 0x100000;
constexpr uint64_t kVa2 = kVa + 16 * kPage;
constexpr uint64_t kMark = 77; // a source page's first word
constexpr int kCoreEvent = 3;  // counters: the object kernel's three, then one a core
constexpr std::int64_t kQuit = 100;
// The full run's own bound where three cores work on one memory: unbounded, it does not end.
constexpr uint8_t kFullBound = 3;

struct alignas(4096) Ram {
	std::array<std::array<uint64_t, 512>, kFrames> page;
};
Ram g_ram;
std::array<mem::Frame, kFrames> g_records;
std::array<bool, kFrames> g_freed;
uint32_t g_next; // the next frame never used

struct alignas(4096) Slots {
	std::array<std::byte, kSlots * sizeof(DomainSlot)> domains;
	std::array<std::byte, kSlots * sizeof(MemorySlot)> memories;
};
Slots g_slots;
obj::ArenaDesc g_domain_arena, g_memory_arena;
obj::ReclaimQueue g_reclaim;
obj::KoidBlock g_koids;

struct Hw { // a core's satp and TLB
	uint64_t root;
	bool leaf;
	Pfn frame;
};
std::array<Hw, kCores> g_hw;
std::array<mm::CoreTlb, kCores> g_tlbs;
std::array<mm::ShootReq, kCores> g_reqs;
std::array<std::int64_t, kCores> g_seen;
uint64_t g_asid_lock;
uint32_t g_setup_core;

DomainSlot& domain(uint32_t i)
{
	return *reinterpret_cast<DomainSlot*>(g_slots.domains.data() +
	                                      std::size_t{i} * sizeof(DomainSlot));
}
MemorySlot& memory(uint32_t i)
{
	return *reinterpret_cast<MemorySlot*>(g_slots.memories.data() +
	                                      std::size_t{i} * sizeof(MemorySlot));
}

// Every 32-bit lock's word in the model: a domain's space_lock, a memory's object lock.
std::array<uint64_t, std::size_t{2} * kSlots> g_locks;
uint64_t* lock_word(const uint32_t* p)
{
	for (uint32_t i = 1; i < kSlots; i++) {
		if (p == &domain(i).space_lock) {
			return &g_locks[i];
		}
		if (p == &memory(i).header.lock) {
			return &g_locks[kSlots + i];
		}
	}
	ck::expect(false, "a lock the model does not know");
	return g_locks.data();
}

uint64_t* frame_at(uint64_t pfn)
{
	ck::expect(pfn != 0 && pfn < g_next && !g_freed[pfn % kFrames], "a frame used after its free");
	return g_ram.page[pfn % kFrames].data();
}
Pfn frame_take()
{
	const Pfn p = g_next++;
	ck::expect(p < kFrames, "out of the model's frames");
	ck::observe(p);
	return p % kFrames;
}
void frame_give(uint64_t pfn)
{
	(void)frame_at(pfn);
	g_freed[pfn % kFrames] = true;
}

struct World : CheckedWorld {
	static constexpr obj::TableFlaws table_flaws{.no_reuse_delay = true};
	static void lock32(uint32_t* p) { CheckedWorld::lock(lock_word(p)); }
	static void unlock32(uint32_t* p) { CheckedWorld::unlock(lock_word(p)); }
	static void signal(unsigned n)
	{
		if (ck::current_thread() >= 0) { // `reset` has nobody to wake
			CheckedWorld::signal(n);
		}
	}
	static uint64_t table_frame_alloc() { return frame_take(); }
	static void* table_frame(uint64_t pfn) { return frame_at(pfn); }
	static void table_frame_free(uint64_t pfn) { frame_give(pfn); }
};
template <vm::VmFlaws F> struct Flawed : World {
	static constexpr vm::VmFlaws vm_flaws = F;
};
struct EarlyTlb : World {
	static constexpr mm::TlbFlaws tlb_flaws{.free_before_flush = true};
};

struct Phys {
	uint64_t* table(uint64_t pa) { return frame_at(pa / kPage); }
};
struct Tables {
	uint64_t take(uint32_t) { return uint64_t{frame_take()} * kPage; }
	void give(uint32_t, uint64_t pa) { frame_give(pa / kPage); }
};
Phys g_phys;
Tables g_tables;

// For m8 and m10, whose cores run no program: nothing to flush.
struct NoTlb {
	bool fix_spurious(sv::Space& s, Phys& ph, uint64_t va, bool write, bool) const
	{
		const sv::Translation t = sv::translate(s, ph, va);
		return t.ok && (!write || (t.pte & kaos::crucible::PTE_W) != 0);
	}
	template <class Free>
	void finish(sv::Gather& g, Tables& al, uint32_t domain, Free free_leaf) const
	{
		sv::release_tables(g, al, domain);
		for (uint32_t i = 0; i < g.n_leaf_frames; i++) {
			free_leaf(g.leaf_frames[i]);
		}
		g.n_leaf_frames = 0;
	}
	void flush(sv::Gather&) const {}
};
NoTlb g_no_tlb;

uint32_t self()
{
	const int t = ck::current_thread();
	return t >= 0 ? uint32_t(t) : g_setup_core;
}
void wait_event()
{
	const uint32_t me = self();
	ck::kernel_wait_above(kCoreEvent + int(me), g_seen[me]);
	g_seen[me] = ck::kernel_load(kCoreEvent + int(me));
}

// m9's: a model thread is a core, whose TLB keeps kVa's leaf until a fence reaches it.
template <class M> struct Cores {
	using W = M;
	static constexpr uint32_t ASID_BITS_MAX = 3;
	mm::Tlb<Cores>* tlb = nullptr;

	uint32_t self() { return ::self(); }
	mm::CoreTlb& core_tlb(uint32_t i) { return g_tlbs[i]; }
	mm::ShootReq& req(uint32_t i) { return g_reqs[i]; }
	uint64_t started() { return (uint64_t{1} << kCores) - 1; }
	void switch_space(uint64_t root, uint16_t, bool)
	{
		g_hw[::self()] = {.root = root, .leaf = false, .frame = 0};
	}
	uint64_t leave_root()
	{
		switch_space(0, 0, false);
		return 0;
	}
	void tlb_flush(uint16_t, const uint64_t*, uint32_t n, bool all)
	{
		ck::observe(uint64_t{n} << 1 | uint64_t{all}); // the request's fields are plain
		if (n != 0 || all) {
			g_hw[::self()].leaf = false;
		}
	}
	void tlb_flush_global(const uint64_t*, uint32_t, bool) {}
	void tlb_flush_all() { g_hw[::self()].leaf = false; }
	void icache_sync_local() {}
	void lock()
	{
		while (W::exchange(&g_asid_lock, 1, Order::acquire) != 0) {
			tlb->answer_remote();
			wait_event();
		}
	}
	void unlock() { W::store(&g_asid_lock, 0, Order::release); }
	void send_ipi(uint64_t targets, bool)
	{
		for (uint64_t m = targets; m != 0; m &= m - 1) {
			ck::kernel_add(kCoreEvent + __builtin_ctzll(m));
		}
	}
	uint64_t wait_begin() { return 0; }
	void wait_step(uint64_t, uint64_t) { wait_event(); }
	void answered(uint32_t i) { ck::kernel_add(kCoreEvent + int(i)); }
};

template <class M, bool kUserCores> struct Platform {
	using W = M;
	struct F : W {
		static mem::Frame* frame(Pfn p)
		{
			(void)frame_at(p);
			return &g_records[p];
		}
		static uint64_t node_load(Pfn p, unsigned word) { return frame_at(p)[word]; }
		static void node_store(Pfn p, unsigned word, uint64_t v) { frame_at(p)[word] = v; }
		static void zero_frame(Pfn) {} // new, so zero
		static Pfn alloc(bool)
		{
			const Pfn p = frame_take();
			mem::set_counts<F>(p, 0, 1);
			return p;
		}
		static void free(Pfn p) { frame_give(p); }
	};
	using Kernel = obj::Kernel<W, kaos::core::object::Kinds<W>>;

	static Kernel& objects()
	{
		static Kernel k;
		return k;
	}
	static Phys& phys() { return g_phys; }
	static Tables& tables() { return g_tables; }
	static bool svpbmt() { return false; }
	static auto& tlb()
	{
		if constexpr (kUserCores) {
			static Cores<W> cores;
			static mm::Tlb<Cores<W>> tlb{cores};
			cores.tlb = &tlb;
			return tlb;
		} else {
			return g_no_tlb;
		}
	}
	static void charge_frames(uint32_t, std::int64_t) {}
};

template <class T> Region words(T& at, std::size_t bytes, const char* name)
{
	return Region{std::as_writable_bytes(std::span(&at, 1)).subspan(0, bytes), -1, false, name};
}

Model model(const char* name)
{
	Model m;
	m.name = name;
	m.regions = {words(g_locks, sizeof(g_locks), "locks"),
	             words(g_records, sizeof(g_records), "frames"),
	             words(g_memory_arena.lock, 8, "arena"), words(g_reclaim.lock, 8, "reclaim")};
	for (uint32_t i = 1; i < 3; i++) {
		m.regions.push_back(words(domain(i).header, sizeof(obj::ObjectHeader), "domain"));
		m.regions.push_back(words(memory(i).header, sizeof(obj::ObjectHeader), "memory"));
	}
	m.counters = kCoreEvent;
	return m;
}

std::optional<std::string> unfinished(std::span<const bool> done)
{
	for (const bool d : done) {
		if (!d) {
			return "a thread never finished";
		}
	}
	return std::nullopt;
}

// The scenarios' steps over one platform.
template <class P> struct Kit {
	using Vm = vm::Vm<P>;
	using Pinned = typename Vm::Pinned;

	static void check(bool ok, const char* why) { ck::expect(ok, why); }

	static void reset()
	{
		std::memset(&g_ram, 0, sizeof(g_ram));
		std::memset(&g_slots, 0, sizeof(g_slots));
		g_records = {};
		g_freed = {};
		g_next = 1;
		g_locks = {};
		g_reclaim = {};
		g_koids = {};
		const auto arena = [](obj::ArenaDesc& a, std::byte* at, obj::Kind kind, std::size_t size) {
			a = {};
			a.kind = uint8_t(kind);
			a.slot_bytes = uint32_t(size);
			a.capacity = kSlots;
			a.base = reinterpret_cast<uint64_t>(at);
			P::objects().arenas[a.kind] = &a;
		};
		arena(g_domain_arena, g_slots.domains.data(), obj::Kind::domain, sizeof(DomainSlot));
		arena(g_memory_arena, g_slots.memories.data(), obj::Kind::memory, sizeof(MemorySlot));
		P::objects().reclaim = &g_reclaim;
		P::objects().cores = 1;
		P::objects().koids = {};
		Vm::init();
	}
	static DomainSlot& new_domain()
	{
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		(void)P::objects().make(
		    uint8_t(obj::Kind::domain), 0, [](obj::ObjectHeader&) {}, 0, g_koids, 1, o, gen);
		if (o == nullptr) {
			std::abort(); // `reset` cannot go on
		}
		DomainSlot& d = kaos::core::object::domain_of(*o);
		const sv::KRoot kernel{g_tables.take(0), 3, false};
		(void)sv::space_init(d.space, g_phys, g_tables, kernel, 0);
		return d;
	}
	static MemorySlot& new_memory(uint64_t pages, uint64_t flags)
	{
		vm::ObjRef r{};
		(void)Vm::create(0, pages, flags, pages, g_koids, r);
		return Vm::at(r);
	}
	static bool pin(MemorySlot& m, Pinned& p)
	{
		if (P::objects().try_pin(m.header, 1) != obj::PinResult::pinned) {
			return false;
		}
		p = Pinned(&P::objects(), &m.header, 1, ~uint32_t{0}, uint8_t(obj::Kind::memory));
		return true;
	}
	static void map(DomainSlot& d, MemorySlot& m, uint64_t va)
	{
		Pinned p;
		uint64_t at = 0;
		bool prefill = false;
		check(pin(m, p) && Vm::map(d, p, 0, 2, va, true, KAOS_PROT_READ | KAOS_PROT_WRITE, at,
		                           prefill) == KAOS_OK,
		      "a map failed");
	}
	static vm::Fault fault(DomainSlot& d, uint64_t va)
	{
		const vm::Fault f = Vm::fault(d, va, Access::Write);
		ck::observe(uint64_t(f));
		return f;
	}
	static void unmap(DomainSlot& d, uint64_t va)
	{
		uint32_t s = vm::kAgain;
		for (bool resumed = false; s == vm::kAgain; resumed = true) {
			s = Vm::unmap(d, va, 2, resumed);
		}
		check(s == KAOS_OK, "an unmap failed");
	}
	static void shrink(MemorySlot& m, uint64_t pages)
	{
		uint64_t old = 0;
		uint32_t s = vm::kAgain;
		for (bool mine = false; s == vm::kAgain; mine = true) {
			s = Vm::resize(m, pages, mine, old);
		}
		check(s == KAOS_OK, "a shrink failed");
	}
	static void supply(MemorySlot& to, uint64_t page, MemorySlot& from)
	{
		uint64_t at = 0, filled = 0;
		const uint32_t s = Vm::supply(to, page, from, 0, 1, at, filled);
		ck::observe(uint64_t{s} << 1 | filled);
		check(s == KAOS_OK || s == KAOS_OUT_OF_RANGE, "a supply failed");
	}
	// The frame `d` has at `va`, or none.
	static Pfn mapped(DomainSlot& d, uint64_t va)
	{
		const sv::Translation t = sv::translate(d.space, g_phys, va);
		const Pfn p = t.ok ? mem::pfn_of(t.pa) : mem::kNoPfn;
		ck::observe(p);
		return p;
	}
	static bool marked(DomainSlot& d, uint64_t va)
	{
		const Pfn p = mapped(d, va);
		return p != mem::kNoPfn && frame_at(p)[0] == kMark;
	}
	// The source of the supplies, in memory slot 2.
	static void new_source()
	{
		MemorySlot& s = new_memory(1, KAOS_MEM_EAGER);
		(void)Vm::fill_step(s);
		frame_at(Vm::page_at(s, 0))[0] = kMark;
	}
	// The reclaim thread's body, until one object's slot is free.
	static void reclaim()
	{
		for (;;) {
			const std::int64_t seen = ck::kernel_load(int(obj::kReclaimStep));
			while (P::objects().reclaim_run_one(0)) {
			}
			if (ck::kernel_load(int(obj::kSlotFree)) != 0) {
				return;
			}
			ck::kernel_wait_above(int(obj::kReclaimStep), seen);
		}
	}
};

constexpr const char* kAbove = "an entry for a page above the new end";

// Memory 1: two pages, resizable. Domain 1 has it at kVa, domain 2 too, with page 1 there.
template <class W> Result m8()
{
	using K = Kit<Platform<W, false>>;
	Model m = model("mm.m8");
	m.preemption_bound = kFullBound;
	m.reset = [] {
		K::reset();
		DomainSlot &a = K::new_domain(), &b = K::new_domain();
		MemorySlot& mem = K::new_memory(2, KAOS_MEM_RESIZABLE);
		K::map(a, mem, kVa);
		K::map(b, mem, kVa);
		(void)K::fault(b, kVa + kPage);
	};
	m.threads = {[] {
		             K::shrink(memory(1), 1);
		             K::check(K::mapped(domain(1), kVa + kPage) == 0 &&
					              K::mapped(domain(2), kVa + kPage) == 0 &&
					              K::mapped(domain(2), kVa2 + kPage) == 0,
					          kAbove);
	             },
	             [] { (void)K::fault(domain(1), kVa + kPage); },
	             [] {
		             K::map(domain(2), memory(1), kVa2);
		             (void)K::fault(domain(2), kVa2 + kPage);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) {
		return unfinished(done);
	};
	return ck::check(m);
}

// The walk's next mapping, the list's first, goes while the walk is on its way to it.
template <class W> Result m8_unmap()
{
	using K = Kit<Platform<W, false>>;
	Model m = model("mm.m8.unmap");
	m.reset = [] {
		K::reset();
		DomainSlot &a = K::new_domain(), &b = K::new_domain();
		MemorySlot& mem = K::new_memory(2, KAOS_MEM_RESIZABLE);
		K::map(b, mem, kVa);
		K::map(a, mem, kVa);
		(void)K::fault(a, kVa + kPage);
		(void)K::fault(b, kVa + kPage);
	};
	m.threads = {[] {
		             K::shrink(memory(1), 1);
		             K::check(K::mapped(domain(1), kVa + kPage) == 0 &&
					              K::mapped(domain(2), kVa + kPage) == 0,
					          kAbove);
	             },
	             [] { K::unmap(domain(1), kVa); }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (auto why = unfinished(done)) {
			return why;
		}
		if (memory(1).maps_count != 1 || memory(1).resident != 0) {
			return "the memory's mappings or pages are miscounted";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

// An access to kVa on this core: through its TLB, or its walker, which fills it.
void touch(uint64_t root)
{
	Hw& h = g_hw[self()];
	ck::step("walk");
	if (h.root != root) {
		return;
	}
	if (!h.leaf) {
		const sv::Translation t = sv::translate(domain(1).space, g_phys, kVa);
		ck::observe(t.ok);
		if (!t.ok) {
			return;
		}
		h.leaf = true;
		h.frame = mem::pfn_of(t.pa);
	}
	ck::step("use");
	ck::observe(g_freed[h.frame]);
	ck::expect(!g_freed[h.frame], "a frame is free while a TLB has it");
}

template <class W> Result m9()
{
	using P = Platform<W, true>;
	using K = Kit<P>;
	Model m = model("mm.m9");
	static Pfn page;
	auto& tlb = P::tlb();
	m.regions.push_back(words(domain(1).space, 24, "space"));
	m.regions.push_back(words(tlb, sizeof(tlb), "tlb"));
	m.regions.push_back(words(g_asid_lock, 8, "asid"));
	for (uint32_t i = 0; i < kCores; i++) {
		m.regions.push_back(words(g_tlbs[i], 24, "core"));
		m.regions.push_back(words(g_reqs[i], 8, "request"));
	}
	m.counters = kCoreEvent + int(kCores);
	m.reset = [&tlb] {
		static Cores<W> cores;
		cores.tlb = &tlb;
		std::construct_at(&tlb, cores); // the checker clears the regions first
		g_hw = {};
		g_tlbs = {};
		g_reqs = {};
		g_seen = {};
		g_asid_lock = 0;
		g_setup_core = 1;
		K::reset();
		tlb.init(3, kCores);
		DomainSlot& d = K::new_domain();
		MemorySlot& mem = K::new_memory(2, 0);
		K::map(d, mem, kVa);
		(void)K::fault(d, kVa);
		page = K::mapped(d, kVa);
		P::objects().destroy(mem.header, 1); // the mapping's unit is the page's last
		while (P::objects().reclaim_run_one(0)) {
		}
		tlb.switch_to(d.space);
	};
	m.threads = {[] {
		             K::unmap(domain(1), kVa);
		             ck::expect(g_freed[page], "the page was not freed");
		             ck::kernel_add(kCoreEvent + 1, kQuit);
	             },
	             [&tlb] {
		             const uint64_t root = domain(1).space.root_pa;
		             for (;;) {
			             const bool last = g_seen[1] >= kQuit;
			             touch(root);
			             tlb.answer_remote();
			             touch(root);
			             if (last) {
				             return;
			             }
			             wait_event();
		             }
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) {
		return unfinished(done);
	};
	return ck::check(m);
}

// Memory 1: two pages, Paged, both holes, at kVa in domain 1. Memory 2: the source.
template <class K> void paged(uint64_t flags)
{
	K::reset();
	DomainSlot& d = K::new_domain();
	K::map(d, K::new_memory(2, KAOS_MEM_PAGED | flags), kVa);
	K::new_source();
}
// The program goes on with the page, which has what was supplied, whatever became of the memory.
template <class K> void use_page()
{
	const vm::Fault f = K::fault(domain(1), kVa + kPage);
	if (f == vm::Fault::Resolved) {
		ck::expect(K::marked(domain(1), kVa + kPage), "a page before its contents");
	} else {
		ck::expect(f == vm::Fault::Pager || f == vm::Fault::Bus, "a fault of another kind");
	}
}

template <class W, bool kPinned = true> Result m10()
{
	using P = Platform<W, false>;
	using K = Kit<P>;
	Model m = model("mm.m10");
	m.preemption_bound = kFullBound;
	m.reset = [] { paged<K>(0); };
	m.threads = {[] {
		             typename K::Pinned to;
		             if (!kPinned || K::pin(memory(1), to)) {
			             K::supply(memory(1), 1, memory(2));
		             }
	             },
	             use_page<K>,
	             [] {
		             typename K::Pinned p;
		             ck::expect(K::pin(memory(1), p), "the memory ended by itself");
		             P::objects().destroy(memory(1).header, 1);
		             p.reset();
		             K::reclaim();
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (auto why = unfinished(done)) {
			return why;
		}
		const sv::Translation t = sv::translate(domain(1).space, g_phys, kVa + kPage);
		const Pfn kept = t.ok ? mem::pfn_of(t.pa) : mem::kNoPfn;
		const Pfn source = memory(2).root;
		for (Pfn p = 1; p < g_next; p++) {
			const uint64_t counts = ck::peek(&g_records[p]);
			if (g_freed[p] ? counts != 0 : p == kept && counts != mem::counts_word(1, 1)) {
				return "a frame's counts are wrong";
			}
			if (!g_freed[p] && counts != 0 && p != kept && p != source &&
			    g_ram.page[p][0] == kMark && Pfn(g_ram.page[source][0]) != p) {
				return "a supplied page was lost";
			}
		}
		return std::nullopt;
	};
	return ck::check(m);
}

template <class W> Result m10_shrink()
{
	using P = Platform<W, false>;
	using K = Kit<P>;
	Model m = model("mm.m10.shrink");
	m.preemption_bound = kFullBound;
	m.reset = [] {
		paged<K>(KAOS_MEM_RESIZABLE);
		K::supply(memory(1), 0, memory(2)); // so there is an index to cut, by steps
	};
	m.threads = {[] { K::supply(memory(1), 1, memory(2)); }, use_page<K>,
	             [] {
		             K::shrink(memory(1), 1);
		             ck::expect(K::mapped(domain(1), kVa + kPage) == 0, kAbove);
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (auto why = unfinished(done)) {
			return why;
		}
		if (memory(1).size != 1 || memory(1).resident != 1) {
			return "a page above the new end";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

using E = Case::Expect;
using vm::VmFlaws;
// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"mm.m8", E::pass, m8<World>, nullptr, true},
    {"mm.m8.flaw.fault-past-shrink", E::flaw, m8<Flawed<VmFlaws{.fault_past_shrink = true}>>,
	 kAbove},
    {"mm.m8.unmap", E::pass, m8_unmap<World>, nullptr, true},
    {"mm.m8.unmap.flaw.cursor-stays", E::flaw,
	 m8_unmap<Flawed<VmFlaws{.unlink_keeps_cursor = true}>>, kAbove},
    {"mm.m9", E::pass, m9<World>, nullptr, true},
    {"mm.m9.flaw.early-free", E::flaw, m9<Flawed<VmFlaws{.early_free = true}>>,
	 "a frame is free while a TLB has it"},
    {"mm.m9.flaw.free-before-flush", E::flaw, m9<EarlyTlb>, "a frame is free while a TLB has it"},
    {"mm.m10", E::pass, m10<World>, nullptr, true},
    {"mm.m10.flaw.no-pin", E::flaw, m10<World, false>, "a supplied page was lost"},
    {"mm.m10.shrink", E::pass, m10_shrink<World>, nullptr, true},
    {"mm.m10.shrink.flaw.no-end-check", E::flaw,
	 m10_shrink<Flawed<VmFlaws{.supply_past_shrink = true}>>, "a page above the new end"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("memory: an exception ended the run\n", stderr);
		return 2;
	}
}
