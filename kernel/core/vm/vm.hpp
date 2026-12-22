// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Memory objects, mappings and the fault path (LLD-02.4 §4.7, §4.13-§4.15, §4.17): `Zero`, `Eager`
// and `Exec` objects.
//
// Locks: the domain's space_lock (rank 10: its records, tree and page tables), then a Memory's
// object lock (rank 40: its body, index and list of mappings), then the frames'. References to a
// target are released with no lock held: the last one starts its death.
//
// A record holds one reference on its target. If the target is destroyed under it, the pages it
// has mapped stay (their frames have the unit of their entries), a fault on any other is Bus, and
// the record's end finds the incarnation gone and gives nothing back.
//
// Long operations go by steps, one a kernel entry: the caller restarts until it is not `kAgain`.
#pragma once

#include "../sched/rbtree.hpp"
#include "memory.hpp"

#include <crucible/context.hpp>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/object/kernel.hpp>
#include <kaos/object/lock.hpp>
#include <mm/tlb.hpp>

namespace kaos::core::vm {

inline constexpr uint32_t kAgain = ~uint32_t{0}; // not a status: one step done, more to do

enum class Fault : uint8_t { Resolved, Unmapped, Permission, Bus, NoMemory };

// The platform: P::F the frames (MemWorld), P::phys() and P::tables() for sv (the tables charged
// to the space's domain), P::tlb(), and charge_frames.
template <class P>
concept VmPlatform = mem::MemWorld<typename P::F> && requires(uint32_t domain, int64_t n) {
	P::objects();
	P::phys();
	P::tables();
	P::tlb();
	{ P::charge_frames(domain, n) } -> std::same_as<void>; // frames_used; 0: the kernel
};

#ifdef KAOS_VM_FLAW_EARLY_FREE // the control: a mapping's frames go before the shootdown
inline constexpr bool kFlawEarlyFree = true;
#else
inline constexpr bool kFlawEarlyFree = false;
#endif

template <VmPlatform P> class Vm
{
  public:
	using W = typename P::W;
	using F = typename P::F;
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Pinned = typename Kernel::Pinned;
	using Order = sync::Order;
	using Status = obj::Status;

	static void init()
	{
		object::Kinds<W>::ops[uint8_t(obj::Kind::memory)] = {.teardown_small = empty,
		                                                     .teardown_step = teardown};
	}

	// ---- §4.7: mem_create ----------------------------------------------------------------------

	// The arguments' checks, after EXEC's authority.
	static uint32_t check_create(uint64_t pages, uint64_t flags, uint64_t max)
	{
		constexpr uint64_t eager = KAOS_MEM_EAGER, exec = KAOS_MEM_EXEC, paged = KAOS_MEM_PAGED,
		                   contiguous = KAOS_MEM_CONTIGUOUS, attr = KAOS_MEM_ATTR_MASK,
		                   p2 =
		                       paged | contiguous | attr | KAOS_MEM_WITHIN_REACH; // PAGED: M6.paged
		const bool resizable = (flags & KAOS_MEM_RESIZABLE) != 0;
		if ((flags & ~(p2 | eager | exec | KAOS_MEM_RESIZABLE)) != 0 || (flags & attr) == attr ||
		    pages > mem::kMemMaxPages || (pages == 0 && !resizable) ||
		    (resizable && (max < pages || max == 0 || max > mem::kMemMaxPages ||
		                   (flags & (eager | exec | contiguous)) != 0)) ||
		    ((flags & exec) != 0 && (flags & (paged | contiguous | attr)) != 0) ||
		    ((flags & eager) != 0 && (flags & paged) != 0)) {
			return KAOS_INVALID;
		}
		return (flags & p2) != 0 ? KAOS_UNSUPPORTED : KAOS_OK;
	}
	static uint32_t rights_of(uint64_t flags)
	{
		return uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_MAP_READ | KAOS_RIGHT_MAP_WRITE |
		       ((flags & KAOS_MEM_RESIZABLE) != 0 ? uint32_t{KAOS_RIGHT_RESIZE} : 0) |
		       ((flags & KAOS_MEM_EXEC) != 0 ? uint32_t{KAOS_RIGHT_MAP_EXEC} : 0);
	}
	// The object, which no handle names yet, with one reference; an Eager or Exec one is filled by
	// fill_step.
	static Status create(uint32_t owner, uint64_t pages, uint64_t flags, uint64_t max,
	                     obj::KoidBlock& kb, ObjRef& out)
	{
		obj::ObjectHeader* o = nullptr;
		const Status s = P::objects().make(
		    uint8_t(obj::Kind::memory), owner,
		    [&](obj::ObjectHeader& h) {
			    MemorySlot& m = memory_of(h);
			    zero_body(m);
			    m.backing = (flags & KAOS_MEM_EXEC) != 0    ? Backing::Exec
				            : (flags & KAOS_MEM_EAGER) != 0 ? Backing::Eager
				                                            : Backing::Zero;
			    m.mflags = (flags & KAOS_MEM_RESIZABLE) != 0 ? kMemResizable : 0;
			    m.size = m.shrink_to = pages;
			    m.max = (flags & KAOS_MEM_RESIZABLE) != 0 ? max : pages;
			    m.height = mem::index_height(m.max);
		    },
		    0, kb, 1, o, out.gen);
		if (s == Status::ok) {
			out.kind = uint8_t(obj::Kind::memory);
			out.index = index_of(*o);
		}
		return s;
	}
	static bool filled(const MemorySlot& m)
	{
		return (m.backing != Backing::Eager && m.backing != Backing::Exec) || m.resident == m.size;
	}
	// One step of an Eager object's frames, before anyone else can reach it. False: no memory.
	static bool fill_step(MemorySlot& m)
	{
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		for (uint32_t i = 0; i < mem::kPageUnits && m.resident < m.size; i++) {
			if (add_page(m, m.resident) == mem::kNoPfn) {
				return false;
			}
		}
		return true;
	}
	static MemorySlot& at(const ObjRef& r)
	{
		return memory_of(P::objects().header(r.kind, r.index));
	}
	// Gives back the reference `create` gave.
	static void abandon(const ObjRef& r) { P::objects().release_ref(at(r).header, r.gen); }

	static uint64_t abi_flags(const MemorySlot& m)
	{
		return (m.backing == Backing::Eager   ? uint64_t{KAOS_MEM_EAGER}
		        : m.backing == Backing::Exec  ? uint64_t{KAOS_MEM_EXEC}
		        : m.backing == Backing::Paged ? uint64_t{KAOS_MEM_PAGED}
		                                      : 0) |
		       ((m.mflags & kMemResizable) != 0 ? uint64_t{KAOS_MEM_RESIZABLE} : 0) |
		       ((m.mflags & kMemSealed) != 0 ? uint64_t{KAOS_MEM_SEALED} : 0);
	}

	// ---- §4.15: mappings -----------------------------------------------------------------------

	// [USER_BASE, the support page).
	static uint64_t window_end(const DomainSlot& d)
	{
		return sv::user_top(d.space.levels) - 2 * mem::kPageSize;
	}
	static bool range_ok(const DomainSlot& d, uint64_t va, uint64_t pages)
	{
		const uint64_t end = window_end(d);
		return va % mem::kPageSize == 0 && pages != 0 && va >= crucible::layout::USER_BASE &&
		       va < end && pages <= (end - va) / mem::kPageSize;
	}
	// READ, WRITE with it, EXEC without WRITE.
	static bool prot_ok(uint64_t prot)
	{
		return prot == KAOS_PROT_READ || prot == (KAOS_PROT_READ | KAOS_PROT_WRITE) ||
		       prot == KAOS_PROT_EXEC || prot == (KAOS_PROT_READ | KAOS_PROT_EXEC);
	}
	static uint8_t prot_of_rights(uint32_t rights)
	{
		return uint8_t(((rights & KAOS_RIGHT_MAP_READ) != 0 ? KAOS_PROT_READ : 0U) |
		               ((rights & KAOS_RIGHT_MAP_WRITE) != 0 ? KAOS_PROT_WRITE : 0U) |
		               ((rights & KAOS_RIGHT_MAP_EXEC) != 0 ? KAOS_PROT_EXEC : 0U));
	}

	// Maps `pages` pages of `target` from `first` on, at `hint` if `fixed`, else in the first gap
	// at or above it. The caller has checked prot_ok, and that the handle's rights cover `prot`.
	static uint32_t map(DomainSlot& d, Pinned& target, uint64_t first, uint64_t pages,
	                    uint64_t hint, bool fixed, uint8_t prot, uint64_t& va)
	{
		const uint64_t most = (window_end(d) - crucible::layout::USER_BASE) / mem::kPageSize;
		if (pages == 0 || pages > most || hint % mem::kPageSize != 0 ||
		    (fixed && !range_ok(d, hint, pages))) {
			return KAOS_INVALID;
		}
		MemorySlot& m = memory_of(*target.obj);
		if (first > m.max || pages > m.max - first) {
			return KAOS_OUT_OF_RANGE;
		}
		if (const Status s = P::objects().add_ref(m.header); s != Status::ok) {
			return uint32_t(s);
		}
		const uint32_t s = map_locked(d, target, first, pages, hint, fixed, prot, va);
		if (s != KAOS_OK) {
			P::objects().release_ref(m.header, target.gen);
		}
		return s;
	}

	// One step. `resumed`: an earlier step has unmapped something, so nothing left is the end.
	static uint32_t unmap(DomainSlot& d, uint64_t va, uint64_t pages, bool resumed)
	{
		if (!range_ok(d, va, pages)) {
			return KAOS_INVALID;
		}
		Released gone;
		const uint32_t s = unmap_step(d, va, va + pages * mem::kPageSize, resumed, gone);
		release(gone);
		return s;
	}

	// One step; `cursor` is 0 at the first, and where to go on after it.
	static uint32_t protect(DomainSlot& d, uint64_t va, uint64_t pages, uint8_t prot,
	                        uint64_t& cursor)
	{
		if (!range_ok(d, va, pages)) {
			return KAOS_INVALID;
		}
		const uint64_t end = va + pages * mem::kPageSize;
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
		if (cursor == 0) {
			if (const uint32_t s = protect_records(d, va, end, prot); s != KAOS_OK) {
				return s;
			}
			cursor = va;
		}
		// The entries there are, by their records: another thread may have changed those since.
		const Idx n = first_over(d, cursor);
		if (n == 0 || rec(d, n).va >= end) {
			return KAOS_OK;
		}
		const MapRecord& r = rec(d, n);
		const uint64_t from = r.va > cursor ? r.va : cursor, to = r.end() < end ? r.end() : end;
		auto&& ph = P::phys();
		auto&& al = P::tables();
		sv::Gather batch; // NOLINT(cppcoreguidelines-pro-type-member-init): its own rule
		const sv::StepResult step = sv::protect(d.space, ph, al, from, to - from, r.prot, batch);
		P::tlb().finish(batch, al, d.space.domain, [](uint64_t) {});
		if ((r.prot & sv::ProtX) != 0) {
			sync_icache(d.space);
		}
		cursor = step.next;
		return cursor >= end ? uint32_t{KAOS_OK} : kAgain;
	}

	// ---- §4.17: faults -------------------------------------------------------------------------

	static Fault fault(DomainSlot& d, uint64_t va, crucible::Access access)
	{
		using crucible::Access;
		const uint8_t need = access == Access::Write     ? sv::ProtW
		                     : access == Access::Execute ? sv::ProtX
		                                                 : sv::ProtR;
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
		const Idx n = first_over(d, va);
		if (n == 0 || rec(d, n).va > va) {
			return Fault::Unmapped;
		}
		const MapRecord& r = rec(d, n);
		if ((r.prot & need) == 0) {
			return Fault::Permission;
		}
		auto&& ph = P::phys();
		const uint64_t page_va = va & ~(mem::kPageSize - 1);
		// Another thread was here first, or this core's TLB remembers less than the table says.
		if (P::tlb().fix_spurious(d.space, ph, page_va, access == Access::Write,
		                          access == Access::Execute)) {
			return Fault::Resolved;
		}
		Pinned target;
		if (!pin(r.target, target)) {
			return Fault::Bus;
		}
		const Fault f = fill(d, r, memory_of(*target.obj), page_va);
		if (f == Fault::Resolved && (r.prot & sv::ProtX) != 0) {
			sync_icache(d.space);
		}
		return f;
	}

	// ---- The end of an address space (§4.15) ---------------------------------------------------

	// One step: every record as by unmap, then the table's frames. True: done.
	static bool teardown_step(DomainSlot& d)
	{
		if (d.map_root != 0) {
			Released gone;
			(void)unmap_step(d, 0, ~uint64_t{0}, true, gone);
			release(gone);
			return false;
		}
		if (d.map_dir != mem::kNoPfn) {
			Frames frames{index_of(d.header)};
			for (uint32_t i = 0; i < mem::kFanout; i++) {
				if (const Pfn leaf = Pfn(F::node_load(d.map_dir, i)); leaf != mem::kNoPfn) {
					frames.give(leaf);
				}
			}
			frames.give(d.map_dir);
			d.map_dir = mem::kNoPfn;
		}
		return true;
	}

  private:
	using SpaceGuard = obj::TicketGuard<W>;
	using ObjectGuard = obj::TicketGuard<W>;

	// Frames charged to a domain, each with the one unit of who took it.
	struct Frames {
		uint32_t domain;
		Pfn take(bool zero)
		{
			P::charge_frames(domain, 1);
			const Pfn p = F::alloc(zero);
			if (p == mem::kNoPfn) {
				P::charge_frames(domain, -1);
			}
			return p;
		}
		void give(Pfn p)
		{
			P::charge_frames(domain, -1);
			mem::drop<F>(p);
		}
	};
	using Index = mem::PageIndex<F, Frames>;

	struct Records {
		DomainSlot* d;
		RbLink& link(Idx n) const { return rec(*d, n).link; }
		bool less(Idx a, Idx b) const { return rec(*d, a).va < rec(*d, b).va; }
	};
	using Tree = sched::RbTreeIn<Records>;

	// Targets whose records are gone, for release() after the locks.
	struct Released {
		ObjRef ref[16]{};
		uint32_t n = 0;
		bool full() const { return n == 16; }
	};

	static uint32_t index_of(const obj::ObjectHeader& o) { return P::objects().index_of(o); }
	static uint32_t owner_of(const MemorySlot& m)
	{
		return W::load32(&m.header.owner, Order::relaxed);
	}
	static void zero_body(MemorySlot& m)
	{
		auto* b = reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(&m) + obj::kHeaderBytes);
		for (size_t i = 0; i < (sizeof(m) - obj::kHeaderBytes) / 8; i++) {
			b[i] = 0;
		}
	}

	// ---- The object ----------------------------------------------------------------------------

	static bool empty(obj::ObjectHeader& o) { return memory_of(o).root == mem::kNoPfn; }
	static bool teardown(obj::ObjectHeader& o)
	{
		MemorySlot& m = memory_of(o);
		Frames frames{owner_of(m)};
		return Index::drop_step(m.root, m.height, o.cursor, frames);
	}
	// A zeroed frame at `page`, under the object's lock.
	static Pfn add_page(MemorySlot& m, uint64_t page)
	{
		Frames frames{owner_of(m)};
		const Pfn p = frames.take(true);
		if (p == mem::kNoPfn) {
			return p;
		}
		if (!Index::insert(m.root, m.height, page, p, frames)) {
			frames.give(p);
			return mem::kNoPfn;
		}
		m.resident++;
		return p;
	}
	static bool pin(const ObjRef& r, Pinned& out)
	{
		obj::ObjectHeader& o = P::objects().header(r.kind, r.index);
		obj::PinResult got;
		while ((got = P::objects().try_pin(o, r.gen)) == obj::PinResult::limit) {
		} // pins last one step
		if (got != obj::PinResult::pinned) {
			return false;
		}
		out = Pinned(&P::objects(), &o, r.gen, 0, r.kind);
		return true;
	}
	static void release(const Released& gone)
	{
		for (uint32_t i = 0; i < gone.n; i++) {
			Pinned p;
			if (pin(gone.ref[i], p)) { // else its count went with it
				P::objects().release_ref(*p.obj, gone.ref[i].gen);
			}
		}
	}

	// ---- The records ---------------------------------------------------------------------------

	static MapRecord& rec(DomainSlot& d, Idx n)
	{
		const Pfn leaf = Pfn(F::node_load(d.map_dir, n / kLeafRecords));
		return static_cast<MapRecord*>(W::table_frame(leaf))[n % kLeafRecords];
	}
	static MapRecord& rec(uint64_t id)
	{
		return rec(
		    object::domain_of(P::objects().header(uint8_t(obj::Kind::domain), uint32_t(id >> 32))),
		    Idx(id));
	}
	// The first record that ends above `va`: the one that has it, or the next.
	static Idx first_over(DomainSlot& d, uint64_t va)
	{
		Idx best = 0;
		for (Idx n = d.map_root; n != 0;) {
			const MapRecord& r = rec(d, n);
			if (r.end() > va) {
				best = n;
				n = r.link.left;
			} else {
				n = r.link.right;
			}
		}
		return best;
	}
	static uint32_t take_record(DomainSlot& d, Idx& n)
	{
		if (d.map_free != 0) {
			n = d.map_free;
			d.map_free = rec(d, n).link.left;
			rec(d, n) = {};
			return KAOS_OK;
		}
		const Idx at = d.map_next == 0 ? 1 : d.map_next; // 0 is none
		if (at == kMapsPerDomain) {
			return KAOS_LIMIT;
		}
		Frames frames{index_of(d.header)};
		if (d.map_dir == mem::kNoPfn) {
			d.map_dir = frames.take(true);
		}
		if (d.map_dir == mem::kNoPfn) {
			return KAOS_NO_MEMORY;
		}
		if (F::node_load(d.map_dir, at / kLeafRecords) == mem::kNoPfn) {
			const Pfn leaf = frames.take(true);
			if (leaf == mem::kNoPfn) {
				return KAOS_NO_MEMORY;
			}
			F::node_store(d.map_dir, at / kLeafRecords, leaf);
		}
		n = at;
		d.map_next = at + 1;
		return KAOS_OK;
	}
	static void give_record(DomainSlot& d, Idx n)
	{
		rec(d, n) = {};
		rec(d, n).link.left = d.map_free;
		d.map_free = n;
	}
	// At the head of its target's list; the target's lock is held.
	static void link_target(DomainSlot& d, Idx n, MemorySlot& m)
	{
		MapRecord& r = rec(d, n);
		const uint64_t id = map_id(index_of(d.header), n);
		r.obj_prev = 0;
		r.obj_next = m.maps_head;
		if (m.maps_head != 0) {
			rec(m.maps_head).obj_prev = id;
		}
		m.maps_head = id;
		m.maps_count++;
	}
	static void unlink_target(MapRecord& r)
	{
		Pinned p;
		if (!pin(r.target, p)) {
			return; // destroyed: its list went with it
		}
		MemorySlot& m = memory_of(*p.obj);
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		(r.obj_prev != 0 ? rec(r.obj_prev).obj_next : m.maps_head) = r.obj_next;
		if (r.obj_next != 0) {
			rec(r.obj_next).obj_prev = r.obj_prev;
		}
		m.maps_count--;
	}

	// The first gap of `len` bytes at or above `from`, or 0.
	static uint64_t gap(DomainSlot& d, uint64_t from, uint64_t len)
	{
		const Tree t{Records{&d}};
		const uint64_t end = window_end(d);
		uint64_t at = from;
		for (Idx n = first_over(d, from); n != 0; n = t.next(n)) {
			const MapRecord& r = rec(d, n);
			if (r.va >= at && r.va - at >= len) {
				break;
			}
			at = r.end();
		}
		return at < end && end - at >= len ? at : 0;
	}

	static uint32_t map_locked(DomainSlot& d, Pinned& target, uint64_t first, uint64_t pages,
	                           uint64_t hint, bool fixed, uint8_t prot, uint64_t& va)
	{
		constexpr uint64_t base = crucible::layout::USER_BASE;
		const uint64_t len = pages * mem::kPageSize;
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
		if (fixed) {
			const Idx n = first_over(d, hint);
			if (n != 0 && rec(d, n).va < hint + len) {
				return KAOS_CONFLICT;
			}
			va = hint;
		} else {
			uint64_t from = hint != 0 ? hint : d.map_hint;
			from = from < base || from >= window_end(d) ? base : from;
			va = gap(d, from, len);
			if (va == 0 && from != base) {
				va = gap(d, base, len);
			}
			if (va == 0) {
				return KAOS_NO_MEMORY;
			}
		}
		Idx n = 0;
		if (const uint32_t s = take_record(d, n); s != KAOS_OK) {
			return s;
		}
		MapRecord& r = rec(d, n);
		r.va = va;
		r.pages = pages;
		r.first = first;
		r.target = {index_of(*target.obj), target.kind, {}, target.gen};
		r.prot = prot;
		r.maxprot = prot_of_rights(target.rights);
		r.attr = uint8_t(sv::Attr::Cached);
		Tree{Records{&d}}.insert(d.map_root, n);
		d.map_count++;
		if (hint == 0) {
			d.map_hint = va + len;
		}
		MemorySlot& m = memory_of(*target.obj);
		const ObjectGuard og(&m.header.lock, obj::kRankObject);
		link_target(d, n, m);
		return KAOS_OK;
	}

	// ---- Cutting ranges ------------------------------------------------------------------------

	// The part of record `n` from `at` on becomes the new record `n2`, with a reference of its own
	// if the target still lives. LIMIT: at the target's ceiling, and nothing changed.
	static uint32_t split(DomainSlot& d, Idx n, uint64_t at, Idx n2)
	{
		MapRecord& r = rec(d, n);
		MapRecord& s = rec(d, n2);
		Pinned p;
		const bool alive = pin(r.target, p);
		if (alive) {
			if (const Status st = P::objects().add_ref(*p.obj); st != Status::ok) {
				return uint32_t(st);
			}
		}
		const uint64_t before = (at - r.va) / mem::kPageSize;
		s = r;
		s.link = {};
		s.va = at;
		s.pages = r.pages - before;
		s.first = r.first + before;
		r.pages = before;
		Tree{Records{&d}}.insert(d.map_root, n2);
		d.map_count++;
		if (alive) {
			MemorySlot& m = memory_of(*p.obj);
			const ObjectGuard g(&m.header.lock, obj::kRankObject);
			link_target(d, n2, m);
		}
		return KAOS_OK;
	}
	static uint32_t split_at(DomainSlot& d, Idx n, uint64_t at)
	{
		Idx n2 = 0;
		if (const uint32_t s = take_record(d, n2); s != KAOS_OK) {
			return s;
		}
		const uint32_t s = split(d, n, at, n2);
		if (s != KAOS_OK) {
			give_record(d, n2);
		}
		return s;
	}

	// Unmaps from the first records in [va, end) on: at most UNMAP_STEP_LEAVES pages and
	// Released's records.
	static uint32_t unmap_step(DomainSlot& d, uint64_t va, uint64_t end, bool resumed,
	                           Released& gone)
	{
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
		auto&& ph = P::phys();
		auto&& al = P::tables();
		sv::Gather batch; // NOLINT(cppcoreguidelines-pro-type-member-init): its own rule
		// Cut the records at the range's ends first: that alone can fail, with nothing unmapped.
		for (const uint64_t cut : {va, end}) {
			const Idx n = resumed ? 0 : first_over(d, cut);
			if (n != 0 && rec(d, n).va < cut) {
				if (const uint32_t s = split_at(d, n, cut); s != KAOS_OK) {
					return s;
				}
			}
		}
		while (!gone.full()) {
			const Idx n = first_over(d, va);
			if (n == 0 || rec(d, n).va >= end) {
				return resumed ? KAOS_OK : KAOS_INVALID;
			}
			resumed = true;
			// Already cut, unless another thread mapped here between two steps.
			if (rec(d, n).va < va) {
				if (const uint32_t s = split_at(d, n, va); s != KAOS_OK) {
					return s;
				}
				continue;
			}
			if (rec(d, n).end() > end) {
				if (const uint32_t s = split_at(d, n, end); s != KAOS_OK) {
					return s;
				}
			}
			MapRecord& r = rec(d, n);
			const sv::StepResult step =
			    sv::unmap(d.space, ph, al, r.va, r.end() - r.va, batch); // whole leaves: no split
			if (kFlawEarlyFree) {
				for (uint32_t i = 0; i < batch.n_leaf_frames; i++) {
					mem::map_unref<F>(mem::pfn_of(batch.leaf_frames[i]));
				}
				batch.n_leaf_frames = 0;
			}
			P::tlb().finish(batch, al, d.space.domain,
			                [](uint64_t e) { mem::map_unref<F>(mem::pfn_of(e)); });
			if (step.next < r.end()) { // more of it next time: it keeps what is left
				r.first += (step.next - r.va) / mem::kPageSize;
				r.pages -= (step.next - r.va) / mem::kPageSize;
				r.va = step.next;
				return kAgain;
			}
			unlink_target(r);
			gone.ref[gone.n++] = r.target;
			Tree{Records{&d}}.erase(d.map_root, n);
			d.map_count--;
			give_record(d, n);
		}
		return kAgain;
	}

	// vm_protect's checks and the records: all of [va, end) mapped, `prot` within what each may
	// have, a record of its own at both ends.
	static uint32_t protect_records(DomainSlot& d, uint64_t va, uint64_t end, uint8_t prot)
	{
		const Tree t{Records{&d}};
		const Idx head = first_over(d, va);
		bool allowed = true;
		uint64_t at = va;
		for (Idx n = head; at < end; n = t.next(n)) {
			if (n == 0 || rec(d, n).va > at) {
				return KAOS_INVALID;
			}
			allowed = allowed && (prot & ~uint32_t{rec(d, n).maxprot}) == 0;
			at = rec(d, n).end();
		}
		if (!allowed) {
			return KAOS_NO_RIGHTS;
		}
		if (rec(d, head).va < va) {
			if (const uint32_t s = split_at(d, head, va); s != KAOS_OK) {
				return s;
			}
		}
		for (Idx n = first_over(d, va); n != 0 && rec(d, n).va < end; n = t.next(n)) {
			if (rec(d, n).end() > end) {
				if (const uint32_t s = split_at(d, n, end); s != KAOS_OK) {
					return s; // records cut in two, their rights as they were
				}
			}
		}
		for (Idx n = first_over(d, va); n != 0 && rec(d, n).va < end; n = t.next(n)) {
			rec(d, n).prot = prot;
		}
		return KAOS_OK;
	}

	// ---- One page ------------------------------------------------------------------------------

	static Fault fill(DomainSlot& d, const MapRecord& r, MemorySlot& m, uint64_t page_va)
	{
		auto&& ph = P::phys();
		auto&& al = P::tables();
		const uint64_t page = r.first + (page_va - r.va) / mem::kPageSize;
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		if (page >= (m.size < m.shrink_to ? m.size : m.shrink_to)) {
			return Fault::Bus;
		}
		if (sv::translate(d.space, ph, page_va).ok) { // there with less than the record now allows
			sv::Gather batch; // NOLINT(cppcoreguidelines-pro-type-member-init): its own rule
			(void)sv::protect(d.space, ph, al, page_va, mem::kPageSize, r.prot, batch);
			P::tlb().finish(batch, al, d.space.domain, [](uint64_t) {});
			(void)P::tlb().fix_spurious(d.space, ph, page_va, false, false); // this core's entry
			return Fault::Resolved;
		}
		Pfn p = Index::lookup(m.root, m.height, page);
		if (p == mem::kNoPfn) {
			p = add_page(m, page);
			if (p == mem::kNoPfn) {
				return Fault::NoMemory;
			}
		}
		if (!mem::map_ref<F>(p)) {
			return Fault::Bus;
		}
		if (sv::map(d.space, ph, al, page_va, mem::pa_of(p), mem::kPageSize, r.prot,
		            sv::Attr(r.attr), sv::MAP_NO_LARGE, false) != sv::Status::ok) {
			mem::map_unref<F>(p); // the object still holds it
			return Fault::NoMemory;
		}
		return Fault::Resolved;
	}

	// Every core that may run the space fetches what was stored before now; one that joins it later
	// does so as it joins (switch_space).
	static void sync_icache(sv::Space& s)
	{
		sv::Gather batch; // NOLINT(cppcoreguidelines-pro-type-member-init): its own rule
		batch.space = &s;
		batch.icache = true;
		batch.all = true;
		P::tlb().flush(batch);
	}
};

} // namespace kaos::core::vm
