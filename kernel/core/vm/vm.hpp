// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Memory objects, mappings and the fault path (LLD-02.4 §4.7, §4.13-§4.15, §4.17): `Zero`, `Eager`,
// `Exec` and `Paged` objects and slices. A `Paged` hole is ipc/paging.hpp's to ask for.
//
// Locks: the domain's space_lock (rank 10: its records, tree and page tables), then a Memory's
// object lock (rank 40: its body, index and list of mappings), then the frames'. References to a
// target are released with no lock held: the last one starts its death.
//
// A WINDOW's record is mapped whole from the start, and its pages have no frames. The window's end
// takes its entries away, but not the record: the addresses stay used until they are unmapped. The
// window's slot is there for as long as a record is on its list, so that a domain can take one off
// though the window is dying.
//
// A record holds one reference on its target. If the target is destroyed under it, the pages it
// has mapped stay (their frames have the unit of their entries), a fault on any other is Bus, and
// the record's end finds the incarnation gone and gives nothing back.
//
// Long operations go by steps, one a kernel entry: the caller restarts until it is not `kAgain`.
#pragma once

#include "../sched/rbtree.hpp"
#include "memory.hpp"

#include <bit>
#include <crucible/context.hpp>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/version.h>
#include <kaos/object/kernel.hpp>
#include <kaos/object/lock.hpp>
#include <mm/tlb.hpp>
#include <utility>

namespace kaos::core::vm {

inline constexpr uint32_t kAgain = ~uint32_t{0}; // not a status: one step done, more to do

inline constexpr uint32_t kSupplyStep = 16; // pages copied a step

// Pager: a Paged object's hole, for its pager to fill.
enum class Fault : uint8_t { Resolved, Unmapped, Permission, Bus, NoMemory, Limit, Pager };
struct PageWanted {
	ObjRef pager; // an Endpoint or a Badge
	uint64_t page;
	bool write;
};

// The platform: P::F the frames (MemWorld), P::phys() and P::tables() for sv (the tables charged
// to the space's domain), P::tlb(), and charge_frames.
template <class P>
concept VmPlatform = mem::MemWorld<typename P::F> && requires(uint32_t domain, int64_t n) {
	{ P::svpbmt() } -> std::same_as<bool>;
	P::objects();
	P::phys();
	P::tables();
	P::tlb();
	{ P::charge_frames(domain, n) } -> std::same_as<void>; // frames_used; 0: the kernel
};

// The deliberate breaks of the controls and the models (§8), all false in the kernel. A test's
// build sets one by its macro, a model by its world.
struct VmFlaws {
	bool early_free = false;          // a mapping's frames go before the shootdown
	bool size_first = false;          // a shrink stores its size before its last step
	bool no_prefill = false;          // sealing leaves the mappings' entries to faults
	bool supply_past_shrink = false;  // a SUPPLY does not look at a shrink's end
	bool fault_past_shrink = false;   // nor does a fault
	bool unlink_keeps_cursor = false; // a walk is not told that its next mapping goes
	bool scan_keeps_write = false;    // a SCAN that clears leaves the entries writable
	bool discard_dirty = false;       // DISCARD takes a Paged object's dirty pages too
	bool hint_only_grows = false;     // an address that is free again is not looked at
};
template <class W> consteval VmFlaws vm_flaws_of()
{
	if constexpr (requires { W::vm_flaws; }) {
		return W::vm_flaws;
	} else {
		VmFlaws f;
#ifdef KAOS_VM_FLAW_HINT_ONLY_GROWS
		f.hint_only_grows = true;
#endif
#ifdef KAOS_VM_FLAW_EARLY_FREE
		f.early_free = true;
#endif
#ifdef KAOS_VM_FLAW_SIZE_FIRST
		f.size_first = true;
#endif
#ifdef KAOS_VM_FLAW_NO_PREFILL
		f.no_prefill = true;
#endif
#ifdef KAOS_VM_FLAW_SUPPLY_PAST_SHRINK
		f.supply_past_shrink = true;
#endif
#ifdef KAOS_VM_FLAW_SCAN_KEEPS_WRITE
		f.scan_keeps_write = true;
#endif
#ifdef KAOS_VM_FLAW_DISCARD_DIRTY
		f.discard_dirty = true;
#endif
		return f;
	}
}

template <VmPlatform P> class Vm
{
  public:
	using W = typename P::W;
	using F = typename P::F;
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Pinned = typename Kernel::Pinned;
	using Order = sync::Order;
	using Status = obj::Status;
	static constexpr VmFlaws kFlaws = vm_flaws_of<W>();
	// Whether the world has frames within a reach, in runs and uncached (§4.4, §4.6).
	static constexpr bool kReach = requires(const mem::Within& w) { F::run_alloc(0, w, false); };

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
		                   p2 = contiguous | attr | KAOS_MEM_WITHIN_REACH;
		const bool resizable = (flags & KAOS_MEM_RESIZABLE) != 0;
		// What takes a2 or a3 for something else, and what the kernel has to write to itself.
		if (((flags & (contiguous | KAOS_MEM_WITHIN_REACH)) != 0 &&
		     (flags & (paged | KAOS_MEM_RESIZABLE)) != 0) ||
		    ((flags & paged) != 0 && (flags & attr) != 0) ||
		    ((flags & contiguous) != 0 ? max > mem::kMaxOrder
		                               : (flags & KAOS_MEM_WITHIN_REACH) != 0 && max != 0)) {
			return KAOS_INVALID; // one page needs no alignment
		}
		if ((flags & ~(p2 | eager | exec | paged | KAOS_MEM_RESIZABLE)) != 0 ||
		    (flags & attr) == attr || pages > mem::kMemMaxPages || (pages == 0 && !resizable) ||
		    (resizable && (max < pages || max == 0 || max > mem::kMemMaxPages ||
		                   (flags & (eager | exec | contiguous)) != 0)) ||
		    ((flags & exec) != 0 && (flags & (paged | contiguous | attr)) != 0) ||
		    ((flags & eager) != 0 && (flags & paged) != 0)) {
			return KAOS_INVALID;
		}
		const bool can = kReach && ((flags & attr) == 0 || P::svpbmt());
		return (flags & p2) != 0 && !can ? KAOS_UNSUPPORTED : KAOS_OK;
	}
	static uint32_t rights_of(uint64_t flags)
	{
		return uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_MAP_READ | KAOS_RIGHT_MAP_WRITE |
		       ((flags & KAOS_MEM_RESIZABLE) != 0 ? uint32_t{KAOS_RIGHT_RESIZE} : 0) |
		       ((flags & KAOS_MEM_EXEC) != 0 ? uint32_t{KAOS_RIGHT_MAP_EXEC} : 0);
	}
	// The object, which no handle names yet, with one reference; an Eager or Exec one is filled by
	// fill_step. A Paged one has a hold of its `pager` like a handle's: the CALL of a session too,
	// so that its server is told when the last memory of it is gone.
	static Status create(uint32_t owner, uint64_t pages, uint64_t flags, uint64_t max,
	                     obj::KoidBlock& kb, ObjRef& out, const ObjRef& pager = {},
	                     const mem::Within& within = {})
	{
		if (pager.gen != 0) {
			if (const Status s = hold_pager(pager); s != Status::ok) {
				return s;
			}
		}
		obj::ObjectHeader* o = nullptr;
		const Status s = P::objects().make(
		    uint8_t(obj::Kind::memory), owner,
		    [&](obj::ObjectHeader& h) {
			    MemorySlot& m = memory_of(h);
			    zero_body(m);
			    m.backing = (flags & KAOS_MEM_CONTIGUOUS) != 0 ? Backing::Contiguous
				            : (flags & KAOS_MEM_EXEC) != 0     ? Backing::Exec
				            : (flags & KAOS_MEM_EAGER) != 0    ? Backing::Eager
				            : (flags & KAOS_MEM_PAGED) != 0    ? Backing::Paged
				                                               : Backing::Zero;
			    m.attr = uint8_t((flags & KAOS_MEM_ATTR_MASK) >> KAOS_MEM_ATTR_SHIFT);
			    m.within = within;
			    if (m.backing == Backing::Contiguous) { // `max` is its alignment
				    const auto fits = uint8_t(std::bit_width(pages - 1));
				    m.contig_order = fits > max ? fits : uint8_t(max);
			    }
			    if ((flags & KAOS_MEM_RESIZABLE) != 0) {
				    m.mflags |= kMemResizable;
			    }
			    if ((flags & KAOS_MEM_WITHIN_REACH) != 0) {
				    m.mflags |= kMemWithinReach;
			    }
			    m.size = m.shrink_to = pages;
			    m.max = (flags & KAOS_MEM_RESIZABLE) != 0 ? max : pages;
			    m.height = mem::index_height(m.max);
			    m.pager = pager;
		    },
		    0, kb, 1, o, out.gen);
		if (s == Status::ok) {
			out.kind = uint8_t(obj::Kind::memory);
			out.index = index_of(*o);
		} else if (pager.gen != 0) {
			drop_pager(pager);
		}
		return s;
	}
	// An object of frames the kernel has already, page i being `frame(i)` with the one unit it
	// holds: whole and sealed from the start (K.51). One reference, as from `create`.
	template <class Of>
	static Status create_of(uint64_t pages, obj::KoidBlock& kb, Of&& frame, ObjRef& out)
	{
		if (const Status s = create(0, pages, KAOS_MEM_EAGER, pages, kb, out); s != Status::ok) {
			return s;
		}
		MemorySlot& m = at(out);
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		Frames nodes{0};
		for (; m.resident < pages; m.resident++) {
			if (!Index::insert(m.root, m.height, m.resident, frame(m.resident), nodes)) {
				return Status::no_memory;
			}
		}
		m.mflags |= kMemSealed;
		return Status::ok;
	}
	// The frame of a page of an object only its maker has yet, zeroed if it was not there;
	// kNoPfn: no memory.
	static Pfn make_page(MemorySlot& m, uint64_t page)
	{
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		const Pfn p = Index::lookup(m.root, m.height, page);
		return p != mem::kNoPfn ? p : add_page(m, page);
	}
	// The frame of a page that is there: of an object whose pages stay (Eager, Exec, sealed).
	static Pfn page_at(MemorySlot& m, uint64_t page)
	{
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		return Index::lookup(m.root, m.height, page);
	}
	// A unit of a page's frame for a thread's message page (LLD-02.1 §3.3). INVALID: no such page,
	// or not one that stays.
	static uint32_t hold_page(MemorySlot& m, uint64_t page, Pfn& p)
	{
		const Source from(m);
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		const bool stays = m.backing == Backing::Eager || m.backing == Backing::Contiguous ||
		                   m.backing == Backing::Slice || (m.mflags & kMemSealed) != 0;
		if (!stays || page >= m.size || uncached(m)) {
			return KAOS_INVALID;
		}
		if (m.backing == Backing::Slice && from.parent.obj == nullptr) {
			return KAOS_REVOKED;
		}
		p = lookup(m, from, page);
		if (p == mem::kNoPfn) {
			return KAOS_INVALID;
		}
		return mem::hold<F>(p) ? KAOS_OK : KAOS_LIMIT;
	}
	static void drop_page(Pfn p) { mem::drop<F>(p); }

	// §4.16: lends pages of an object to a stream, from `first` on, holes filled: `put(i, frame)`
	// for each, `done` of them. INVALID: past its end. BAD_ADDRESS: a hole that is its pager's to
	// fill. OUT_OF_RANGE: a frame that is not `within` the device's reach.
	template <class Within, class Put>
	static uint32_t loan(MemorySlot& m, uint64_t first, uint32_t pages, Within&& within, Put&& put,
	                     uint32_t& done)
	{
		const Source from(m);
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		for (done = 0; done < pages; done++) {
			const uint64_t page = first + done;
			if (page >= end_of(m)) {
				return KAOS_INVALID;
			}
			Pfn p = lookup(m, from, page);
			if (p == mem::kNoPfn) {
				if (m.backing == Backing::Slice) {
					return KAOS_REVOKED;
				}
				if (m.backing == Backing::Paged) {
					return KAOS_BAD_ADDRESS;
				}
				p = add_page(m, page);
				if (p == mem::kNoPfn) {
					return KAOS_NO_MEMORY;
				}
			}
			if (!within(p)) {
				return KAOS_OUT_OF_RANGE;
			}
			if (!mem::loan<F>(p)) {
				return KAOS_LIMIT;
			}
			if (m.backing == Backing::Paged) { // the device may write it, and no entry tells
				Index::mark(m.root, m.height, page, mem::kSoftBits);
			}
			m.loaned++;
			put(done, p);
		}
		return KAOS_OK;
	}
	// The loans of `n` pages of it have ended, whether it has the pages still or not.
	static void unloaned(const ObjRef& r, uint32_t n)
	{
		Pinned p;
		if (n != 0 && pin(r, p)) {
			MemorySlot& m = memory_of(*p.obj);
			const ObjectGuard g(&m.header.lock, obj::kRankObject);
			m.loaned -= n;
		}
	}
	// The reference of who named it.
	static void let_go(const ObjRef& r) { release_target(r); }
	// A zeroed frame of a domain's that is no object's; kNoPfn: no memory.
	static Pfn frame_take(uint32_t domain) { return Frames{domain}.take(true); }
	static void frame_give(uint32_t domain, Pfn p) { Frames{domain}.give(p); }
	static bool filled(const MemorySlot& m)
	{
		return (m.backing != Backing::Eager && m.backing != Backing::Exec &&
		        m.backing != Backing::Contiguous) ||
		       m.resident == m.size;
	}
	// One step of an Eager object's frames, before anyone else can reach it. False: no memory.
	static bool fill_step(MemorySlot& m)
	{
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		if constexpr (kReach) {
			if (m.backing == Backing::Contiguous) {
				return run_step(m);
			}
		}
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

	// §4.9: a view of `pages` pages of `parent` from `first` on, whose pages are all there and
	// stay. The object as from `create`. A slice of a slice is one of the memory below it.
	static uint32_t slice(uint32_t owner, Pinned& parent, uint64_t first, uint64_t pages,
	                      obj::KoidBlock& kb, ObjRef& out)
	{
		MemorySlot& p = memory_of(*parent.obj);
		ObjRef of{index_of(*parent.obj), uint8_t(obj::Kind::memory), {}, parent.gen};
		uint8_t sealed = 0, attr = 0;
		{
			const ObjectGuard g(&p.header.lock, obj::kRankObject);
			sealed = p.mflags & kMemSealed;
			attr = p.attr;
			if (pages == 0 || (p.backing != Backing::Eager && p.backing != Backing::Contiguous &&
			                   p.backing != Backing::Slice && sealed == 0)) {
				return KAOS_INVALID;
			}
			if (first > p.size || pages > p.size - first) {
				return KAOS_OUT_OF_RANGE;
			}
			if (p.backing == Backing::Slice) {
				of = p.other;
				first += p.other_first;
			}
		}
		Pinned root;
		if (!pin(of, root)) {
			return KAOS_REVOKED;
		}
		if (const Status s = P::objects().add_ref(*root.obj); s != Status::ok) {
			return uint32_t(s);
		}
		obj::ObjectHeader* o = nullptr;
		const Status s = P::objects().make(
		    uint8_t(obj::Kind::memory), owner,
		    [&](obj::ObjectHeader& h) {
			    MemorySlot& m = memory_of(h);
			    zero_body(m);
			    m.backing = Backing::Slice;
			    m.attr = attr;
			    m.mflags = sealed;
			    m.size = m.shrink_to = m.max = pages;
			    m.other = of;
			    m.other_first = first;
		    },
		    0, kb, 1, o, out.gen);
		if (s != Status::ok) {
			P::objects().release_ref(*root.obj, of.gen);
			return uint32_t(s);
		}
		out.kind = uint8_t(obj::Kind::memory);
		out.index = index_of(*o);
		return KAOS_OK;
	}

	// What a thread's call had begun when it ended without its last step (§4.10).
	static void step_abandon(sched::ThreadSlot& t)
	{
		const ObjRef r{t.step_index, uint8_t(obj::Kind::memory), {}, t.step_gen};
		const sched::StepKind kind = std::exchange(t.step_kind, sched::StepKind::None);
		if (kind == sched::StepKind::Create) {
			abandon(r);
		} else if (kind == sched::StepKind::Operate) {
			Pinned p;
			if (pin(r, p)) {
				MemorySlot& m = memory_of(*p.obj);
				const ObjectGuard g(&m.header.lock, obj::kRankObject);
				if (shrinking(m)) {
					m.shrink_to = m.size; // the pages already gone are holes
				}
				end_op(m);
			}
		}
	}

	// ---- §4.10, §4.11, §4.8: the step operations
	// -------------------------------------------------

	// One step of RESIZE. `mine`: an earlier step of this call has set `op`.
	static uint32_t resize(MemorySlot& m, uint64_t pages, bool mine, uint64_t& old)
	{
		{
			const ObjectGuard g(&m.header.lock, obj::kRankObject);
			old = m.size;
			if (!mine) {
				if ((m.mflags & kMemResizable) == 0) {
					return KAOS_INVALID;
				}
				if (pages > m.max) {
					return KAOS_OUT_OF_RANGE;
				}
				if (m.op != Op::None) {
					return KAOS_BUSY;
				}
				m.shrink_to = pages;
				if (pages >= m.size) {
					m.size = pages;
					return KAOS_OK;
				}
				if (kFlaws.size_first) {
					m.size = pages;
				}
				begin_walk(m, Op::ShrinkMaps, pages);
			} else if (!shrinking(m) || pages != m.shrink_to) {
				return KAOS_INVALID; // someone changed the call's arguments under it
			}
		}
		// No fault puts a page at shrink_to or above back, so these ends stay the ends.
		if (m.op == Op::ShrinkMaps) {
			uint32_t s = KAOS_OK;
			if (walk(m, pages, s,
			         [](DomainSlot& d, const MapRecord& r, MemorySlot&, uint64_t& page) {
				         const uint64_t from = r.va + (page - r.first) * mem::kPageSize;
				         page += (unmap_leaves(d, from, r.end() - from) - from) / mem::kPageSize;
				         return uint32_t{KAOS_OK};
			         })) {
				const ObjectGuard g(&m.header.lock, obj::kRankObject);
				m.op = Op::ShrinkDrop;
				m.op_page = pages;
			}
			return kAgain;
		}
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		Frames frames{owner_of(m)};
		uint64_t dropped = 0;
		const bool done = Index::drop_step(m.root, m.height, m.op_page, frames, pages, dropped);
		m.resident -= dropped;
		if (!done) {
			return kAgain;
		}
		m.size = pages;
		end_op(m);
		return KAOS_OK;
	}

	// One step of SEAL. NO_MEMORY before every page is there: not sealed, what was added stays.
	// After that the object is sealed, and a SEAL that could not fill a mapping may be repeated.
	static uint32_t seal(MemorySlot& m, bool mine)
	{
		{
			const ObjectGuard g(&m.header.lock, obj::kRankObject);
			if (!mine) {
				if (m.backing != Backing::Zero && m.backing != Backing::Eager &&
				    m.backing != Backing::Contiguous) {
					return KAOS_INVALID;
				}
				if ((m.mflags & (unsigned{kMemSealed} | kMemUnfilled)) == kMemSealed) {
					return KAOS_OK;
				}
				if (m.op != Op::None) {
					return KAOS_BUSY;
				}
				if ((m.mflags & kMemSealed) != 0) {
					begin_walk(m, Op::SealFill, 0);
				} else {
					m.op = Op::SealBack;
					m.op_page = 0;
				}
			}
			if (m.op == Op::SealBack) {
				return back_step(m);
			}
			if (m.op != Op::SealFill) {
				return KAOS_INVALID;
			}
		}
		uint32_t s = KAOS_OK;
		const bool done =
		    kFlaws.no_prefill ||
		    walk(m, 0, s, [](DomainSlot& d, const MapRecord& r, MemorySlot& o, uint64_t& page) {
			    return fill_range(d, r, o, page);
		    });
		if (!done && s == KAOS_OK) {
			return kAgain;
		}
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		if (s == KAOS_OK) {
			m.mflags &= uint8_t(~unsigned{kMemUnfilled});
		}
		end_op(m);
		return s;
	}

	// One step of SUPPLY (§4.18): the holes among `pages` pages of `to` from `first` on, copied
	// from `from`, whose own holes give zeroes. `at`: the pages done, 0 at the first step.
	static uint32_t supply(MemorySlot& m, uint64_t first, MemorySlot& s, uint64_t source_first,
	                       uint64_t pages, uint64_t& at, uint64_t& filled)
	{
		if (at == 0) {
			if (m.backing != Backing::Paged || pages == 0 || pages > KAOS_SUPPLY_MAX_PAGES ||
			    uncached(s)) {
				return KAOS_INVALID;
			}
			if (!within(m, first, pages) || !within(s, source_first, pages)) {
				return KAOS_OUT_OF_RANGE;
			}
		}
		const Source below(s);
		for (uint32_t i = 0; i < kSupplyStep && at < pages; i++, at++) {
			Pfn p = mem::kNoPfn;
			{
				const ObjectGuard g(&s.header.lock, obj::kRankObject);
				p = lookup(s, below, source_first + at);
				if (p != mem::kNoPfn && !mem::hold<F>(p)) {
					return KAOS_LIMIT;
				}
			}
			const uint32_t r = supply_page(m, first + at, p, filled);
			if (p != mem::kNoPfn) {
				mem::drop<F>(p);
			}
			if (r != KAOS_OK) {
				return r;
			}
		}
		return at == pages ? uint32_t{KAOS_OK} : kAgain;
	}

	// ---- §4.19: SCAN and DISCARD ------------------------------------------------------------

	// What is counted for a Paged object's pages: a page is `accessed` from the fault that gave
	// an entry to it, and `dirty` from the fault of the first store. So an entry is writable only
	// while its page is dirty, and to forget that a page was used is to take its entries away.
	// Nothing here asks what the hardware does with a leaf's A and D (LLD-01.5 §4.4).
	static constexpr uint32_t kScanWords = KAOS_MEM_SCAN_MAX / 64;
	static constexpr uint64_t soft_of(uint64_t what)
	{
		return ((what & KAOS_MEM_SCAN_ACCESSED) != 0 ? mem::kSoftA : 0) |
		       ((what & KAOS_MEM_SCAN_DIRTY) != 0 ? mem::kSoftD : 0);
	}
	// SCAN's first step: the marks of `pages` pages from `first` on, a bit a page, and with CLEAR
	// those that were asked for are gone. kAgain: there are mappings, and scan_maps goes on.
	static uint32_t scan(MemorySlot& m, uint64_t first, uint64_t pages, uint64_t what,
	                     uint64_t* accessed, uint64_t* dirty)
	{
		const bool clear = (what & KAOS_MEM_SCAN_CLEAR) != 0;
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		if (m.backing != Backing::Paged) {
			return KAOS_INVALID;
		}
		if (first > m.size || pages > m.size - first) {
			return KAOS_OUT_OF_RANGE;
		}
		if (clear && m.op != Op::None) {
			return KAOS_BUSY;
		}
		for (uint64_t at = 0; at < pages; at += 64) {
			const auto n = uint32_t(pages - at < 64 ? pages - at : 64);
			Index::soft(m.root, m.height, first + at, n, clear ? soft_of(what) : 0,
			            accessed[at / 64], dirty[at / 64]);
		}
		if (!clear || m.maps_head == 0) {
			return KAOS_OK;
		}
		begin_walk(m, Op::ScanMaps, first);
		return kAgain;
	}
	// The marks that scan() took are back: its answer could not be given.
	static void scan_undo(MemorySlot& m, uint64_t first, uint64_t pages, uint64_t what,
	                      const uint64_t* accessed, const uint64_t* dirty)
	{
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		if ((what & KAOS_MEM_SCAN_CLEAR) == 0) {
			return;
		}
		for (uint64_t i = 0; i < pages && first + i < m.size; i++) {
			const uint64_t bits =
			    ((what & KAOS_MEM_SCAN_ACCESSED) != 0 && (accessed[i / 64] >> i % 64 & 1) != 0
			         ? mem::kSoftA
			         : 0) |
			    ((what & KAOS_MEM_SCAN_DIRTY) != 0 && (dirty[i / 64] >> i % 64 & 1) != 0
			         ? mem::kSoftD
			         : 0);
			if (bits != 0) {
				Index::mark(m.root, m.height, first + i, bits);
			}
		}
		if (m.op == Op::ScanMaps) {
			end_op(m);
		}
	}
	// A later step of a SCAN that cleared: the next store to each page, or with ACCESSED its next
	// use, is a fault again. A store that got through before its entry was reached is in the page
	// before the call returns, and the pager copies after that.
	static uint32_t scan_maps(MemorySlot& m, uint64_t first, uint64_t pages, uint64_t what)
	{
		{
			const ObjectGuard g(&m.header.lock, obj::kRankObject);
			if (m.op != Op::ScanMaps) {
				return KAOS_INVALID;
			}
		}
		if (!kFlaws.scan_keeps_write &&
		    !range_walk(m, first, pages, (what & KAOS_MEM_SCAN_ACCESSED) != 0)) {
			return kAgain;
		}
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		end_op(m);
		return KAOS_OK;
	}
	static uint32_t refs(const MemorySlot& m) { return W::load32(&m.header.refs, Order::relaxed); }

	// One step of DISCARD. `mine`: an earlier step of this call has set `op`. `gone` and `kept`
	// count on: the pages given back, and a Paged object's dirty ones, which stay.
	//
	// The pages go first and their entries after them. Until its entry is gone a page can still
	// be read where it was mapped, as before the call; a store to it is a fault, since a clean
	// page has no writable entry, and fill() takes the entry of a page that is gone away itself.
	static uint32_t discard(MemorySlot& m, uint64_t first, uint64_t pages, bool mine,
	                        uint64_t& gone, uint64_t& kept)
	{
		{
			const ObjectGuard g(&m.header.lock, obj::kRankObject);
			if (!mine) {
				if ((m.backing != Backing::Zero && m.backing != Backing::Paged) ||
				    (m.mflags & kMemSealed) != 0 || pages == 0) {
					return KAOS_INVALID;
				}
				if (first > m.size || pages > m.size - first) {
					return KAOS_OUT_OF_RANGE;
				}
				if (m.op != Op::None) {
					return KAOS_BUSY;
				}
				m.op = Op::DiscardDrop;
				m.op_cursor = 0;
				m.op_page = first;
			} else if (m.op != Op::DiscardDrop && m.op != Op::DiscardMaps) {
				return KAOS_INVALID;
			}
			if (m.op == Op::DiscardDrop) {
				Frames frames{owner_of(m)};
				const uint64_t keep =
				    m.backing == Backing::Paged && !kFlaws.discard_dirty ? mem::kSoftD : 0;
				const uint64_t end = first + pages < m.size ? first + pages : m.size;
				for (uint32_t i = 0; i < mem::kPageUnits && m.op_page < end; i++, m.op_page++) {
					const uint32_t was = Index::discard(m.root, m.height, m.op_page, keep, frames);
					gone += was == 1;
					kept += was == 2;
					m.resident -= was == 1;
				}
				if (m.op_page < end) {
					return kAgain;
				}
				if (m.maps_head == 0) {
					end_op(m);
					return KAOS_OK;
				}
				begin_walk(m, Op::DiscardMaps, first);
				return kAgain;
			}
		}
		if (!range_walk(m, first, pages, true)) {
			return kAgain;
		}
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		end_op(m);
		return KAOS_OK;
	}

	static uint64_t abi_flags(const MemorySlot& m)
	{
		return (m.backing == Backing::Eager        ? uint64_t{KAOS_MEM_EAGER}
		        : m.backing == Backing::Exec       ? uint64_t{KAOS_MEM_EXEC}
		        : m.backing == Backing::Paged      ? uint64_t{KAOS_MEM_PAGED}
		        : m.backing == Backing::Contiguous ? uint64_t{KAOS_MEM_CONTIGUOUS}
		                                           : 0) |
		       uint64_t{m.attr} << KAOS_MEM_ATTR_SHIFT |
		       ((m.mflags & kMemWithinReach) != 0 ? uint64_t{KAOS_MEM_WITHIN_REACH} : 0) |
		       ((m.mflags & kMemResizable) != 0 ? uint64_t{KAOS_MEM_RESIZABLE} : 0) |
		       ((m.mflags & kMemSealed) != 0 ? uint64_t{KAOS_MEM_SEALED} : 0);
	}

	// ---- §4.15: mappings -----------------------------------------------------------------------

	// [USER_BASE, the support page), or the platform's own window (LLD-12.2 §4.1).
	static uint64_t window_base()
	{
		if constexpr (requires { P::user_window(); }) {
			return P::user_window().base;
		} else {
			return crucible::layout::USER_BASE;
		}
	}
	static uint64_t window_end(const DomainSlot& d)
	{
		if constexpr (requires { P::user_window(); }) {
			return P::user_window().end;
		} else {
			return sv::user_top(d.space.levels) - 2 * mem::kPageSize;
		}
	}
	static bool range_ok(const DomainSlot& d, uint64_t va, uint64_t pages)
	{
		const uint64_t end = window_end(d);
		return va % mem::kPageSize == 0 && pages != 0 && va >= window_base() && va < end &&
		       pages <= (end - va) / mem::kPageSize;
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
	// `prefill`: the target is sealed, so the caller goes on with map_fill.
	static uint32_t map(DomainSlot& d, Pinned& target, uint64_t first, uint64_t pages,
	                    uint64_t hint, bool fixed, uint8_t prot, uint64_t& va, bool& prefill)
	{
		const uint64_t most = (window_end(d) - window_base()) / mem::kPageSize;
		if (pages == 0 || pages > most || hint % mem::kPageSize != 0 ||
		    (fixed && !range_ok(d, hint, pages))) {
			return KAOS_INVALID;
		}
		KAOS_WORLD_ASSERT(W, target.obj != nullptr);
		obj::ObjectHeader& o = *target.obj;
		const uint64_t max = is_window(target.kind) ? hw::window_of(o).pages : memory_of(o).max;
		if (first > max || pages > max - first) {
			return KAOS_OUT_OF_RANGE;
		}
		if (const Status s = P::objects().add_ref(o); s != Status::ok) {
			return uint32_t(s);
		}
		const uint32_t s = map_locked(d, target, first, pages, hint, fixed, prot, va, prefill);
		if (s != KAOS_OK) {
			P::objects().release_ref(o, target.gen);
		}
		return s;
	}

	// One step of a new mapping's entries, from `at` on, up to `end`.
	static uint32_t map_fill(DomainSlot& d, Pinned& target, uint64_t& at, uint64_t end)
	{
		if (kFlaws.no_prefill) {
			return KAOS_OK;
		}
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
		const Idx n = first_over(d, at);
		if (n == 0 || rec(d, n).va >= end) {
			return KAOS_OK;
		}
		KAOS_WORLD_ASSERT(W, target.obj != nullptr);
		const MapRecord& r = rec(d, n);
		if (r.target.kind != target.kind || r.target.index != index_of(*target.obj) ||
		    r.target.gen != target.gen) {
			return KAOS_OK; // another thread has unmapped it and mapped something else
		}
		if (is_window(target.kind)) {
			at = at > r.va ? at : r.va;
			return !window_fill(d, r, hw::window_of(*target.obj), at) ? uint32_t{KAOS_NO_MEMORY}
			       : at >= end                                        ? uint32_t{KAOS_OK}
			                                                          : kAgain;
		}
		uint64_t page = r.first + (at > r.va ? (at - r.va) / mem::kPageSize : 0);
		const uint32_t s = fill_range(d, r, memory_of(*target.obj), page);
		at = r.va + (page - r.first) * mem::kPageSize;
		return s != KAOS_OK ? s : at >= end ? uint32_t{KAOS_OK} : kAgain;
	}

	// §4.10's SYNC_ICACHE: every core that runs the space fetches what was stored before now.
	static uint32_t sync_range(DomainSlot& d, uint64_t va, uint64_t length)
	{
		const uint64_t end = window_end(d);
		if (va > end || length > end - va) {
			return KAOS_INVALID;
		}
		if (length != 0) {
			const SpaceGuard g(&d.space_lock, obj::kRankSpace);
			if (d.space.root_pa == 0) {
				return KAOS_REVOKED; // reaped
			}
			sync_icache(d.space);
		}
		return KAOS_OK;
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
		// A tracked page's entry gets its W back at its next store, if the record still has it.
		const uint8_t now = (r.flags & kMapTracked) != 0 ? unwritable(r.prot) : r.prot;
		const sv::StepResult step = sv::protect(d.space, ph, al, from, to - from, now, batch);
		P::tlb().finish(batch, al, d.space.domain, [](uint64_t) {});
		if ((r.prot & sv::ProtX) != 0) {
			sync_icache(d.space);
		}
		cursor = step.next;
		return cursor >= end ? uint32_t{KAOS_OK} : kAgain;
	}

	// ---- §4.17: faults -------------------------------------------------------------------------

	// On Pager, `want` is what to ask for; without it, the caller cannot wait.
	static Fault fault(DomainSlot& d, uint64_t va, crucible::Access access,
	                   PageWanted* want = nullptr)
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
			return is_window(r.target.kind) ? Fault::Unmapped : Fault::Bus;
		}
		if (is_window(r.target.kind)) { // vm_map has yet to come to it, or vm_protect
			uint64_t at = page_va;
			if (!sv::translate(d.space, ph, page_va).ok) {
				return window_fill(d, r, hw::window_of(*target.obj), at) ? Fault::Resolved
				                                                         : Fault::NoMemory;
			}
			allow_more(d, r, page_va);
			return Fault::Resolved;
		}
		const Fault f = fill(d, r, memory_of(*target.obj), page_va, access == Access::Write);
		if (f == Fault::Pager && want != nullptr) {
			*want = {memory_of(*target.obj).pager, r.first + (page_va - r.va) / mem::kPageSize,
			         access == Access::Write};
		}
		if (f == Fault::Resolved && (r.prot & sv::ProtX) != 0) {
			sync_icache(d.space);
		}
		return f;
	}

	// ---- A word's name (LLD-02.9 §4.7) ---------------------------------------------------------

	// The page a word is in, by the memory that has it: one name however it is mapped.
	struct WordAt {
		uint32_t index;
		uint64_t gen;
		uint64_t page;
		const uint32_t* word; // through the direct map; null: it cannot be read just now
	};
	// `then` for the word at `va`, with its mapping held; what that says, or BAD_ADDRESS.
	template <class Fn> static uint32_t at_word(DomainSlot& d, uint64_t va, Fn&& then)
	{
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
		const Idx n = first_over(d, va);
		if (n == 0 || rec(d, n).va > va) {
			return KAOS_BAD_ADDRESS;
		}
		const MapRecord& r = rec(d, n);
		WordAt at{r.target.index, r.target.gen, r.first + (va - r.va) / mem::kPageSize, nullptr};
		{
			Pinned m;
			if (r.target.kind != uint8_t(obj::Kind::memory) || !pin(r.target, m)) {
				return KAOS_BAD_ADDRESS;
			}
			const MemorySlot& s = memory_of(*m.obj);
			if (uncached(s)) {
				return KAOS_BAD_ADDRESS; // the kernel does not reach it
			}
			if (s.backing == Backing::Slice) { // both fixed when it was made
				at.index = s.other.index;
				at.gen = s.other.gen;
				at.page += s.other_first;
			}
		}
		auto&& ph = P::phys();
		const sv::Translation t = sv::translate(d.space, ph, va);
		if (t.ok && (t.pte & crucible::PTE_R) != 0) {
			const uint64_t offset = va % mem::kPageSize / sizeof(uint32_t);
			at.word = static_cast<const uint32_t*>(W::table_frame(mem::pfn_of(t.pa))) + offset;
		}
		return then(at);
	}

	// ---- A debugger's words (LLD-02.7 §4.6) ----------------------------------------------------

	// `n` words at `va` as `d` has them mapped, 8-aligned, KAOS_DEBUG_MAX_WORDS at most: into
	// `buf`, or from it with `store`. It waits for no pager, and a read brings no page: a hole is
	// zeroes. A store that fails at its second page has written the first.
	static uint32_t words(DomainSlot& d, uint64_t va, uint64_t* buf, uint32_t n, bool store)
	{
		constexpr uint64_t kInPage = mem::kPageSize / sizeof(uint64_t);
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
		if (object::life_of(d) != object::Life::live) {
			return KAOS_REVOKED;
		}
		for (uint32_t done = 0; done < n;) {
			const uint64_t at = va + done * sizeof(uint64_t);
			const uint64_t first = at % mem::kPageSize / sizeof(uint64_t);
			const uint32_t part = kInPage - first < n - done ? uint32_t(kInPage - first) : n - done;
			const uint32_t s = with_page(d, at, store, [&](uint64_t* page) { // null: a hole
				for (uint32_t i = 0; i < part; i++) {
					if (store) {
						W::store(&page[first + i], buf[done + i], sync::Order::relaxed);
					} else {
						buf[done + i] =
						    page != nullptr ? W::load(&page[first + i], sync::Order::relaxed) : 0;
					}
				}
			});
			if (s != KAOS_OK) {
				return s;
			}
			done += part;
		}
		return KAOS_OK;
	}

	// ---- Windows (LLD-02.6 §4.4) ---------------------------------------------------------------

	static bool window_unmapped(obj::ObjectHeader& o)
	{
		const ObjectGuard g(&o.lock, obj::kRankObject);
		return hw::window_of(o).maps_head == 0;
	}
	// One step of a dying window's teardown: the entries of its mappings gone, from every TLB too.
	// True: all of them.
	static bool window_unmap_step(obj::ObjectHeader& o)
	{
		hw::WindowSlot& w = hw::window_of(o);
		for (uint32_t i = 0; i < kWalkUnits; i++) {
			Pinned who; // unpinned last, with no lock held
			uint64_t id = 0;
			ObjRef in{};
			{
				const ObjectGuard g(&o.lock, obj::kRankObject);
				id = w.maps_head;
				if (id == 0) {
					return true;
				}
				in = domain_of_record(id);
			}
			if (!pin(in, who)) {
				return false; // a dying domain takes its own mappings down, this one too
			}
			DomainSlot& d = object::domain_of(*who.obj);
			const SpaceGuard g(&d.space_lock, obj::kRankSpace);
			{
				const ObjectGuard og(&o.lock, obj::kRankObject);
				if (w.maps_head != id) {
					continue;
				}
			}
			MapRecord& r = rec(id); // listed, and stays so under the domain's lock
			if (unmap_leaves(d, r.va, r.end() - r.va, false) < r.end()) {
				return false;
			}
			unlink_target(r);
		}
		return false;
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
			mem::drop_page<F>(p);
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
	static bool is_window(uint8_t kind) { return kind == uint8_t(obj::Kind::window); }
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

	static bool empty(obj::ObjectHeader& o)
	{
		const MemorySlot& m = memory_of(o);
		return m.root == mem::kNoPfn && m.other.gen == 0 && m.pager.gen == 0 && m.contig_left == 0;
	}
	static bool teardown(obj::ObjectHeader& o)
	{
		MemorySlot& m = memory_of(o);
		if (m.other.gen != 0) { // a slice: no index, but a reference
			release_target(std::exchange(m.other, {}));
			return true;
		}
		if constexpr (kReach) {
			if (m.contig_left != 0) { // never filled to its end
				run_back(m, m.contig_left < kRunBack ? m.contig_left : kRunBack);
				return false;
			}
		}
		Frames frames{owner_of(m)};
		uint64_t pages = 0;
		if (!Index::drop_step(m.root, m.height, o.cursor, frames, 0, pages)) {
			return false;
		}
		if (m.pager.gen != 0) {
			drop_pager(std::exchange(m.pager, {}));
		}
		return true;
	}
	static bool counted(const ObjRef& pager)
	{
		return (object::Kinds<W>::counted_right(pager.kind) & KAOS_RIGHT_CALL) != 0;
	}
	static Status hold_pager(const ObjRef& r)
	{
		Pinned p;
		if (!pin(r, p)) {
			return Status::revoked;
		}
		Status s = P::objects().add_ref(*p.obj);
		if (s == Status::ok && counted(r)) {
			s = P::objects().side_add(*p.obj);
			if (s != Status::ok) {
				P::objects().release_ref(*p.obj, r.gen);
			}
		}
		return s;
	}
	static void drop_pager(const ObjRef& r)
	{
		P::objects().release_named(P::objects().header(r.kind, r.index), r.gen, counted(r));
	}
	static bool uncached(const MemorySlot& m) { return sv::Attr(m.attr) != sv::Attr::Cached; }
	// One step of a Contiguous object's frames (§4.7 step 6), under its lock: the run at the first,
	// then its pages in their order. False: no memory; the teardown gives back what is there.
	static bool run_step(MemorySlot& m)
	{
		constexpr uint64_t kBlock = uint64_t{1} << mem::kBlockOrder;
		// More than a block of uncached frames leaves the direct map as it is filled.
		const bool by_block = uncached(m) && m.contig_order > mem::kBlockOrder;
		if (m.resident == 0 && m.contig_left == 0) {
			m.contig_pfn = F::run_alloc(m.contig_order, m.within, uncached(m));
			if (m.contig_pfn == mem::kNoPfn) {
				return false;
			}
			m.contig_left = uint32_t{1} << m.contig_order;
			run_trim(m, by_block ? (m.size + kBlock - 1) & ~(kBlock - 1) : m.size);
		}
		Frames nodes{owner_of(m)};
		for (uint32_t i = 0; i < mem::kPageUnits && m.resident < m.size; i++) {
			if (by_block && m.resident % kBlock == 0) {
				if (i != 0) {
					return true; // a step of its own
				}
				if (!F::run_convert(m.contig_pfn)) {
					return false;
				}
				if (m.size - m.resident < kBlock) {
					run_trim(m, m.size - m.resident);
				}
			}
			F::run_zero(m.contig_pfn);
			if (!Index::insert(m.root, m.height, m.resident, m.contig_pfn, nodes)) {
				return false;
			}
			P::charge_frames(nodes.domain, 1);
			m.contig_pfn++;
			m.contig_left--;
			m.resident++;
		}
		return true;
	}
	// The run's frames past its next `keep` are free again.
	static void run_trim(MemorySlot& m, uint64_t keep)
	{
		if (keep < m.contig_left) {
			F::run_free(Pfn(m.contig_pfn + keep), m.contig_left - keep);
			m.contig_left = uint32_t(keep);
		}
	}
	// As are its last `n`, which are of one block, and so of one pool.
	static constexpr uint32_t kRunBack = 1U << mem::kBlockOrder;
	static void run_back(MemorySlot& m, uint32_t n)
	{
		const Pfn end = m.contig_pfn + m.contig_left, most = ((end - 1) % kRunBack) + 1;
		run_trim(m, m.contig_left - (n < most ? n : most));
	}
	// The frame of a page of `m`, zeroed and charged; kNoPfn: no memory.
	static Pfn page_frame(const MemorySlot& m, Frames& frames)
	{
		if constexpr (kReach) {
			if (uncached(m) || m.within.n != 0) {
				P::charge_frames(frames.domain, 1);
				const Pfn p = F::alloc_within(m.within, uncached(m));
				if (p == mem::kNoPfn) {
					P::charge_frames(frames.domain, -1);
				}
				return p;
			}
		}
		return frames.take(true);
	}
	// A zeroed frame at `page`, under the object's lock.
	static Pfn add_page(MemorySlot& m, uint64_t page)
	{
		Frames frames{owner_of(m)};
		const Pfn p = page_frame(m, frames);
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
			release_target(gone.ref[i]);
		}
	}
	static void release_target(const ObjRef& r)
	{
		Pinned p;
		if (pin(r, p)) { // else its count went with it
			P::objects().release_ref(*p.obj, r.gen);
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
	// A record that is linked keeps its domain's slot.
	static ObjRef domain_of_record(uint64_t id)
	{
		ObjRef in{uint32_t(id >> 32), uint8_t(obj::Kind::domain), {}, 0};
		in.gen =
		    obj::generation(W::load(&P::objects().header(in.kind, in.index).state, Order::relaxed));
		return in;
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
	// At the head of its target's list, before any walk's cursor, or after `prev` (whose other half
	// it is: a walk that has yet to reach one has yet to reach both). The target's lock is held.
	static void link_target(DomainSlot& d, Idx n, obj::ObjectHeader& o, uint64_t prev = 0)
	{
		MapRecord& r = rec(d, n);
		const bool window = is_window(r.target.kind);
		const uint64_t id = map_id(index_of(d.header), n);
		uint64_t& head = window ? hw::window_of(o).maps_head : memory_of(o).maps_head;
		uint64_t& from = prev != 0 ? rec(prev).obj_next : head;
		r.flags |= kMapListed;
		r.obj_prev = prev;
		r.obj_next = from;
		if (from != 0) {
			rec(from).obj_prev = id;
		}
		from = id;
		(window ? hw::window_of(o).maps : memory_of(o).maps_count)++;
	}
	static void unlink_target(MapRecord& r)
	{
		if (is_window(r.target.kind)) {
			unlink_window(r);
			return;
		}
		Pinned p;
		if (!pin(r.target, p)) {
			return; // destroyed: its list went with it
		}
		MemorySlot& m = memory_of(*p.obj);
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		uint64_t& from = r.obj_prev != 0 ? rec(r.obj_prev).obj_next : m.maps_head;
		if (m.op_cursor == from && !kFlaws.unlink_keeps_cursor) { // a walk was to go on here
			m.op_cursor = r.obj_next;
			m.op_page = 0;
		}
		from = r.obj_next;
		if (r.obj_next != 0) {
			rec(r.obj_next).obj_prev = r.obj_prev;
		}
		m.maps_count--;
	}

	// The window need not live: see the top. The domain's lock is held.
	static void unlink_window(MapRecord& r)
	{
		if ((r.flags & kMapListed) == 0) {
			return; // its window's end has done it
		}
		hw::WindowSlot& w = hw::window_of(P::objects().header(r.target.kind, r.target.index));
		const ObjectGuard g(&w.header.lock, obj::kRankObject);
		(r.obj_prev != 0 ? rec(r.obj_prev).obj_next : w.maps_head) = r.obj_next;
		if (r.obj_next != 0) {
			rec(r.obj_next).obj_prev = r.obj_prev;
		}
		r.obj_next = r.obj_prev = 0;
		r.flags &= uint8_t(~unsigned{kMapListed});
		w.maps--;
	}
	// The first gap of `len` bytes at or above `from`, or 0. `like`: the physical address a run of
	// large leaves needs its own address to match, or 0.
	static uint64_t gap(DomainSlot& d, uint64_t from, uint64_t len, uint64_t like = 0)
	{
		constexpr uint64_t kLarge = crucible::sv::level_size(1);
		const auto fit = [&](uint64_t va) {
			return len < kLarge || like == 0 ? va : va + ((like - va) & (kLarge - 1));
		};
		const Tree t{Records{&d}};
		const uint64_t end = window_end(d);
		uint64_t at = fit(from);
		for (Idx n = first_over(d, from); n != 0; n = t.next(n)) {
			const MapRecord& r = rec(d, n);
			if (r.va >= at && r.va - at >= len) {
				break;
			}
			at = r.end() > at ? fit(r.end()) : at;
		}
		return at < end && end - at >= len ? at : 0;
	}

	static uint32_t map_locked(DomainSlot& d, Pinned& target, uint64_t first, uint64_t pages,
	                           uint64_t hint, bool fixed, uint8_t prot, uint64_t& va, bool& prefill)
	{
		const uint64_t base = window_base();
		const uint64_t len = pages * mem::kPageSize;
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
		if (object::life_of(d) != object::Life::live) {
			return KAOS_REVOKED; // its reap unmaps under this lock, and must find an end
		}
		if (fixed) {
			const Idx n = first_over(d, hint);
			if (n != 0 && rec(d, n).va < hint + len) {
				return KAOS_CONFLICT;
			}
			va = hint;
		} else {
			uint64_t from = hint != 0 ? hint : d.map_hint;
			from = from < base || from >= window_end(d) ? base : from;
			const uint64_t like = is_window(target.kind)
			                          ? hw::window_of(*target.obj).phys + first * mem::kPageSize
			                          : 0;
			va = gap(d, from, len, like);
			if (va == 0 && from != base) {
				va = gap(d, base, len, like);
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
		r.attr =
		    is_window(target.kind) ? hw::window_of(*target.obj).attr : memory_of(*target.obj).attr;
		r.flags = !is_window(target.kind) && memory_of(*target.obj).backing == Backing::Paged
		              ? kMapTracked
		              : 0;
		Tree{Records{&d}}.insert(d.map_root, n);
		d.map_count++;
		if (hint == 0) {
			d.map_hint = va + len;
		}
		const ObjectGuard og(&target.obj->lock, obj::kRankObject);
		link_target(d, n, *target.obj);
		// Under the lock SEAL sets the flag in: its walk fills this one, or map_fill does.
		prefill = is_window(target.kind) || (memory_of(*target.obj).mflags & kMemSealed) != 0;
		return KAOS_OK;
	}

	// ---- Cutting ranges ------------------------------------------------------------------------

	// The part of record `n` from `at` on becomes the new record `n2`, with a reference of its own
	// if the target still lives. LIMIT: at the target's ceiling, and nothing changed.
	static uint32_t split(DomainSlot& d, Idx n, uint64_t at, Idx n2)
	{
		MapRecord& r = rec(d, n);
		MapRecord& s = rec(d, n2);
		const bool window = is_window(r.target.kind);
		if (window) { // now, so that no unmap needs a frame for it
			auto&& ph = P::phys();
			auto&& al = P::tables();
			if (sv::cut(d.space, ph, al, at) != sv::Status::ok) {
				return KAOS_NO_MEMORY;
			}
		}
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
		if (window ? (r.flags & kMapListed) != 0 : alive) {
			obj::ObjectHeader& o = P::objects().header(r.target.kind, r.target.index);
			const ObjectGuard g(&o.lock, obj::kRankObject);
			link_target(d, n2, o, map_id(index_of(d.header), n));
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

	// One step's entries gone from [va, va + len), then from every TLB, then their units given
	// back. Where to go on. Whole leaves: no split, nothing to allocate.
	static uint64_t unmap_leaves(DomainSlot& d, uint64_t va, uint64_t len, bool frames = true)
	{
		auto&& ph = P::phys();
		auto&& al = P::tables();
		sv::Gather batch; // NOLINT(cppcoreguidelines-pro-type-member-init): its own rule
		const sv::StepResult step = sv::unmap(d.space, ph, al, va, len, batch);
		if (kFlaws.early_free) {
			for (uint32_t i = 0; i < batch.n_leaf_frames; i++) {
				mem::map_unref<F>(mem::pfn_of(batch.leaf_frames[i]));
			}
			batch.n_leaf_frames = 0;
		}
		P::tlb().finish(batch, al, d.space.domain, [&](uint64_t e) {
			if (frames) {
				mem::map_unref<F>(mem::pfn_of(e));
			}
		});
		return step.next;
	}

	// Unmaps from the first records in [va, end) on: at most UNMAP_STEP_LEAVES pages and
	// Released's records.
	static uint32_t unmap_step(DomainSlot& d, uint64_t va, uint64_t end, bool resumed,
	                           Released& gone)
	{
		const SpaceGuard g(&d.space_lock, obj::kRankSpace);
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
			// The next mapping is looked for from here: it gets the tables that stay.
			if (va < d.map_hint && !kFlaws.hint_only_grows) {
				d.map_hint = va;
			}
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
			const uint64_t next = unmap_leaves(d, r.va, r.end() - r.va, !is_window(r.target.kind));
			if (next < r.end()) { // more of it next time: it keeps what is left
				r.first += (next - r.va) / mem::kPageSize;
				r.pages -= (next - r.va) / mem::kPageSize;
				r.va = next;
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

	// ---- The walk of an object's mappings (§4.10) ----------------------------------------------

	static bool shrinking(const MemorySlot& m)
	{
		return m.op == Op::ShrinkMaps || m.op == Op::ShrinkDrop;
	}
	static void begin_walk(MemorySlot& m, Op op, uint64_t from)
	{
		m.op = op;
		m.op_cursor = m.maps_head;
		m.op_page = from;
	}
	static void end_op(MemorySlot& m)
	{
		m.op = Op::None;
		m.op_cursor = 0;
		m.op_page = 0;
	}

	// One step: `f(domain, record, m, page)` for the mappings from op_cursor on, each from its
	// first page at or above `from`; f moves `page` on, up to the record's end. True: past the last
	// mapping. An `s` other than OK ends the step.
	//
	// The lock order is domain before object, so the object's lock is let go between: the pin keeps
	// the domain, and whoever unlinks the record at the cursor moves the cursor on. A mapping made
	// meanwhile is at the head, before the cursor, and made as the operation wants it.
	template <class Fn> static bool walk(MemorySlot& m, uint64_t from, uint32_t& s, Fn&& f)
	{
		for (uint32_t i = 0; i < kWalkUnits; i++) {
			Pinned who; // unpinned last, with no lock held
			uint64_t id = 0;
			ObjRef in{};
			{
				const ObjectGuard g(&m.header.lock, obj::kRankObject);
				id = m.op_cursor;
				if (id == 0) {
					return true;
				}
				in = domain_of_record(id);
			}
			if (!pin(in, who)) { // a dying domain takes its own mappings down
				const ObjectGuard g(&m.header.lock, obj::kRankObject);
				if (m.op_cursor == id) {
					m.op_cursor = rec(id).obj_next;
					m.op_page = 0;
				}
				continue;
			}
			DomainSlot& d = object::domain_of(*who.obj);
			const SpaceGuard g(&d.space_lock, obj::kRankSpace);
			uint64_t page = 0;
			{
				const ObjectGuard og(&m.header.lock, obj::kRankObject);
				if (m.op_cursor != id) {
					continue;
				}
				page = m.op_page;
			}
			const MapRecord& r = rec(id); // linked, and stays so under the domain's lock
			page = page > r.first ? page : r.first;
			page = page > from ? page : from;
			const uint64_t end = r.first + r.pages;
			if (page < end) {
				s = f(d, r, m, page);
			}
			const ObjectGuard og(&m.header.lock, obj::kRankObject);
			if (page >= end) {
				m.op_cursor = r.obj_next;
				page = 0;
			}
			m.op_page = page;
			if (s != KAOS_OK || page != 0) {
				return false;
			}
		}
		return false;
	}
	static constexpr uint32_t kWalkUnits = 16; // mappings a step

	// One step of a walk that an operation has begun: the entries of `pages` pages from `first`
	// on, in every mapping, are gone (`unmap`), or no longer writable. True: past the last mapping.
	static bool range_walk(MemorySlot& m, uint64_t first, uint64_t pages, bool unmap)
	{
		uint32_t s = KAOS_OK;
		const uint64_t end = first + pages;
		return walk(m, first, s,
		            [end, unmap](DomainSlot& d, const MapRecord& r, MemorySlot&, uint64_t& page) {
			            const uint64_t most = r.first + r.pages, to = end < most ? end : most;
			            if (page < to) {
				            const uint64_t from = r.va + (page - r.first) * mem::kPageSize;
				            const uint64_t len = (to - page) * mem::kPageSize;
				            const uint64_t next =
				                unmap ? unmap_leaves(d, from, len) : clean_leaves(d, from, len);
				            page = r.first + (next - r.va) / mem::kPageSize;
			            }
			            if (page >= to) {
				            page = most; // on to the next mapping
			            }
			            return uint32_t{KAOS_OK};
		            });
	}
	// One step's entries in [va, va + len) without W, and no TLB has them writable. Where to go
	// on.
	static uint64_t clean_leaves(DomainSlot& d, uint64_t va, uint64_t len)
	{
		auto&& ph = P::phys();
		auto&& al = P::tables();
		sv::Gather batch; // NOLINT(cppcoreguidelines-pro-type-member-init): its own rule
		const sv::StepResult step = sv::clear_ad(d.space, ph, al, va, len, batch);
		P::tlb().finish(batch, al, d.space.domain, [](uint64_t) {});
		return step.next;
	}
	// A record's rights for an entry that must fault at a store.
	static constexpr uint8_t unwritable(uint8_t prot)
	{
		const auto less = uint8_t(prot & ~unsigned{sv::ProtW});
		return (less & (unsigned{sv::ProtR} | sv::ProtX)) != 0 ? less : uint8_t{sv::ProtR};
	}

	// One step of the pages a sealed object must have. The lock is held.
	static uint32_t back_step(MemorySlot& m)
	{
		for (uint32_t i = 0; i < mem::kPageUnits && m.op_page < m.size; i++, m.op_page++) {
			if (Index::lookup(m.root, m.height, m.op_page) == mem::kNoPfn &&
			    add_page(m, m.op_page) == mem::kNoPfn) {
				end_op(m);
				return KAOS_NO_MEMORY;
			}
		}
		if (m.op_page == m.size) {
			m.mflags = uint8_t((m.mflags & ~unsigned{kMemResizable}) | kMemSealed | kMemUnfilled);
			begin_walk(m, Op::SealFill, 0);
		}
		return kAgain;
	}

	// One step of a record's entries, from `page` of its target on. The domain's lock is held.
	static uint32_t fill_range(DomainSlot& d, const MapRecord& r, MemorySlot& m, uint64_t& page)
	{
		auto&& ph = P::phys();
		uint32_t s = KAOS_OK;
		const Source from(m);
		{
			const ObjectGuard g(&m.header.lock, obj::kRankObject);
			const uint64_t most = r.first + r.pages, end = most < m.size ? most : m.size;
			for (uint32_t i = 0; i < mem::kPageUnits && page < end && s == KAOS_OK; i++) {
				const uint64_t va = r.va + (page - r.first) * mem::kPageSize;
				if (!sv::translate(d.space, ph, va).ok) {
					s = map_page(d, r, m, from, page, va);
				}
				page += s == KAOS_OK;
			}
			if (page >= end && s == KAOS_OK) {
				page = most; // no page is there, nor will be, above a sealed object's size
			}
		}
		if ((r.prot & sv::ProtX) != 0) {
			sync_icache(d.space);
		}
		return s;
	}

	// One step of a window's entries from `at` on, in leaves as large as fit: `at` is where to go
	// on. False: no memory for a table. What is there already stays.
	static bool window_fill(DomainSlot& d, const MapRecord& r, const hw::WindowSlot& w,
	                        uint64_t& at)
	{
		constexpr uint64_t kLarge = sv::level_size(1);
		auto&& ph = P::phys();
		auto&& al = P::tables();
		for (uint32_t i = 0; i < kWindowUnits && at < r.end(); i++) {
			const uint64_t pa = w.phys + r.first * mem::kPageSize + (at - r.va);
			uint64_t len = kLarge - at % kLarge; // up to the next table
			len = len < r.end() - at ? len : r.end() - at;
			switch (
			    sv::map(d.space, ph, al, at, pa, len, r.prot, sv::Attr(r.attr), 0, P::svpbmt())) {
			case sv::Status::ok:
				at += len;
				break;
			case sv::Status::conflict: // some of it is there
				for (const uint64_t end = at + len; at < end; at += mem::kPageSize) {
					if (!sv::translate(d.space, ph, at).ok &&
					    sv::map(d.space, ph, al, at, pa + (at - (end - len)), mem::kPageSize,
					            r.prot, sv::Attr(r.attr), sv::MAP_NO_LARGE,
					            P::svpbmt()) != sv::Status::ok) {
						return false;
					}
				}
				break;
			default:
				return false;
			}
		}
		return true;
	}
	static constexpr uint32_t kWindowUnits = 16; // tables' worth a step

	// ---- One page ------------------------------------------------------------------------------

	// Where an object's pages are: a slice's are its parent's, whose index does not change, so it
	// needs the pin and not the lock. Made before the slice's lock is taken and gone after it.
	struct Source {
		Pinned parent;
		explicit Source(const MemorySlot& m)
		{
			if (m.backing == Backing::Slice) { // both fixed when it was made
				(void)pin(m.other, parent);
			}
		}
	};

	// Under `m`'s lock. kNoPfn: a hole, or a slice whose parent is destroyed.
	static Pfn lookup(const MemorySlot& m, const Source& from, uint64_t page)
	{
		if (m.backing != Backing::Slice) {
			return Index::lookup(m.root, m.height, page);
		}
		if (from.parent.obj == nullptr) {
			return mem::kNoPfn;
		}
		const MemorySlot& below = memory_of(*from.parent.obj);
		return Index::lookup(below.root, below.height, m.other_first + page);
	}
	static uint64_t end_of(const MemorySlot& m)
	{
		return m.size < m.shrink_to ? m.size : m.shrink_to;
	}
	static bool within(MemorySlot& m, uint64_t first, uint64_t pages)
	{
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		return first <= m.size && pages <= m.size - first;
	}
	// A copy of `source`, or zeroes, at `page` if that is a hole below the end.
	static uint32_t supply_page(MemorySlot& m, uint64_t page, Pfn source, uint64_t& filled)
	{
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		if (page >= (kFlaws.supply_past_shrink ? m.size : end_of(m)) ||
		    Index::lookup(m.root, m.height, page) != mem::kNoPfn) {
			return KAOS_OK;
		}
		const Pfn p = add_page(m, page);
		if (p == mem::kNoPfn) {
			return KAOS_NO_MEMORY;
		}
		if (source != mem::kNoPfn) {
			__builtin_memcpy(W::table_frame(p), W::table_frame(source), mem::kPageSize);
		}
		filled++;
		return KAOS_OK;
	}

	// The entry at `va`, where there is none, for `page`: filled if it is a hole. REVOKED: a slice
	// whose parent is destroyed.
	static uint32_t map_page(DomainSlot& d, const MapRecord& r, MemorySlot& m, const Source& from,
	                         uint64_t page, uint64_t va, bool unwritten = false)
	{
		auto&& ph = P::phys();
		auto&& al = P::tables();
		if (m.backing == Backing::Slice && from.parent.obj == nullptr) {
			return KAOS_REVOKED;
		}
		Pfn p = lookup(m, from, page);
		if (p == mem::kNoPfn) {
			p = add_page(m, page);
			if (p == mem::kNoPfn) {
				return KAOS_NO_MEMORY;
			}
		}
		if (!mem::map_ref<F>(p)) {
			return KAOS_LIMIT;
		}
		const uint8_t prot = unwritten ? unwritable(r.prot) : r.prot;
		if (sv::map(d.space, ph, al, va, mem::pa_of(p), mem::kPageSize, prot, sv::Attr(r.attr),
		            sv::MAP_NO_LARGE, P::svpbmt()) != sv::Status::ok) {
			mem::map_unref<F>(p); // the object still holds it
			return KAOS_NO_MEMORY;
		}
		return KAOS_OK;
	}

	// The entry of one page, with all that its record now allows.
	static void allow_more(DomainSlot& d, const MapRecord& r, uint64_t page_va,
	                       bool unwritten = false)
	{
		auto&& ph = P::phys();
		auto&& al = P::tables();
		sv::Gather batch; // NOLINT(cppcoreguidelines-pro-type-member-init): its own rule
		const uint8_t prot = unwritten ? unwritable(r.prot) : r.prot;
		(void)sv::protect(d.space, ph, al, page_va, mem::kPageSize, prot, batch);
		P::tlb().finish(batch, al, d.space.domain, [](uint64_t) {});
		(void)P::tlb().fix_spurious(d.space, ph, page_va, false, false); // this core's entry
	}
	static Fault fill(DomainSlot& d, const MapRecord& r, MemorySlot& m, uint64_t page_va,
	                  bool write)
	{
		auto&& ph = P::phys();
		const uint64_t page = r.first + (page_va - r.va) / mem::kPageSize;
		const Source from(m);
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		if (page >= (kFlaws.fault_past_shrink ? m.size : end_of(m))) {
			return Fault::Bus;
		}
		// A Paged object's page: this is its use, and a store makes it dirty (§4.19). Its entry is
		// writable from then on, and not before.
		const bool tracked = m.backing == Backing::Paged;
		uint64_t entry = 0;
		if (tracked) {
			Index::mark(m.root, m.height, page, mem::kSoftA | (write ? mem::kSoftD : 0));
			entry = Index::entry(m.root, m.height, page);
		}
		const bool unwritten = tracked && (entry & mem::kSoftD) == 0;
		const sv::Translation at = sv::translate(d.space, ph, page_va);
		if (at.ok && tracked && (Pfn(entry) == mem::kNoPfn || mem::pa_of(Pfn(entry)) != at.pa)) {
			(void)unmap_leaves(d, page_va, mem::kPageSize); // of a page that DISCARD took
		} else if (at.ok) { // there with less than the record now allows
			allow_more(d, r, page_va, unwritten);
			return Fault::Resolved;
		}
		if (tracked && Pfn(entry) == mem::kNoPfn) {
			return Fault::Pager;
		}
		const uint32_t s = map_page(d, r, m, from, page, page_va, unwritten);
		return s == KAOS_OK          ? Fault::Resolved
		       : s == KAOS_NO_MEMORY ? Fault::NoMemory
		       : s == KAOS_LIMIT     ? Fault::Limit
		                             : Fault::Bus;
	}

	// `use` for the page of `words` that has `va`, under the space lock. The object keeps the page
	// for that long: it is pinned and locked.
	template <class Fn> static uint32_t with_page(DomainSlot& d, uint64_t va, bool store, Fn&& use)
	{
		if constexpr (requires { P::support_words(d.space, va); }) { // mapped without a record
			if (const uint64_t* w = P::support_words(d.space, va); w != nullptr) {
				if (store) {
					return KAOS_NO_RIGHTS;
				}
				use(const_cast<uint64_t*>(w)); // NOLINT(cppcoreguidelines-pro-type-const-cast)
				return KAOS_OK;
			}
		}
		const Idx n = first_over(d, va);
		if (n == 0 || rec(d, n).va > va) {
			return KAOS_INVALID;
		}
		const MapRecord& r = rec(d, n);
		// Of what is not plain memory, even a look may have an effect.
		if (is_window(r.target.kind) || sv::Attr(r.attr) != sv::Attr::Cached ||
		    (r.prot & (store ? sv::ProtW : sv::ProtR)) == 0) {
			return KAOS_NO_RIGHTS;
		}
		Pinned target;
		if (!pin(r.target, target)) {
			return KAOS_INVALID;
		}
		MemorySlot& m = memory_of(*target.obj);
		const uint64_t index = r.first + (va - r.va) / mem::kPageSize;
		const Source from(m);
		const ObjectGuard g(&m.header.lock, obj::kRankObject);
		if (index >= end_of(m)) {
			return KAOS_INVALID;
		}
		Pfn p = lookup(m, from, index);
		if (p == mem::kNoPfn && m.backing == Backing::Paged) {
			return KAOS_WOULD_BLOCK;
		}
		if (p == mem::kNoPfn && store) {
			p = m.backing == Backing::Slice ? mem::kNoPfn : add_page(m, index);
			if (p == mem::kNoPfn) {
				return KAOS_NO_MEMORY;
			}
		}
		if (store && m.backing == Backing::Paged) { // written past its entries
			Index::mark(m.root, m.height, index, mem::kSoftBits);
		}
		use(p != mem::kNoPfn ? static_cast<uint64_t*>(W::table_frame(p)) : nullptr);
		return KAOS_OK;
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
