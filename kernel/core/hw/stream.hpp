// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What is attached to a stream (LLD-02.6 §3.6, §4.7): the table of its attachments, and the steps
// in which one is made and ended.
//
// An ATTACHMENT owns a run of the stream's pool, which holds the frame of every page it has on
// loan, so its loans end whatever has become of the memory. While one is made or ended (Making,
// Ending) it belongs to one thread, and between two steps of that thread's call to nobody else but
// the stream's teardown: that needs every pin gone, and the thread's next step then finds no
// stream.
//
// Locks: the table is under the stream's own lock (rank 40), never held together with a memory's.
#pragma once

#include "../vm/vm.hpp"
#include "slots.hpp"

#include <crucible/barrier.hpp>
#include <kaos/abi/calls.h>
#include <kaos/abi/structs.h>

namespace kaos::core::hw {

inline constexpr uint32_t kAttachMax = 160, kPoolFrames = 16,
                          kPoolSlots = mem::kPageSize / sizeof(mem::Pfn),
                          kStreamPoolPages = kPoolFrames * kPoolSlots;
inline constexpr uint32_t kLoanStep = 16;                         // pages a step
inline constexpr uint64_t kSyncStep = kLoanStep * mem::kPageSize; // bytes a step

enum class AttachState : uint8_t { Free, Making, Attached, Ending };
inline constexpr uint8_t kNoRec = 0xFF;

struct AttachRec {
	uint64_t memory_gen;
	uint32_t memory;     // an arena index, with one reference
	uint32_t generation; // one more at each use: an attachment's id is generation << 8 | index
	uint16_t pool_first;
	uint16_t pages;
	uint16_t done; // of them, on loan
	AttachState state;
	uint8_t next; // by pool_first
};
struct AttachTable { // a frame
	uint32_t used;
	uint32_t pool_used;
	uint8_t first; // the record lowest in the pool
	uint8_t reserved[3];
	uint32_t next; // Work's, when its stream is gone and its device has stopped
	uint8_t reserved2[48];
	uint64_t pool[kPoolFrames]; // frames of Pfns, 0: none yet
	AttachRec rec[kAttachMax];
	uint8_t reserved1[64];
};
static_assert(sizeof(AttachRec) == 24 && sizeof(AttachTable) == mem::kPageSize &&
              offsetof(AttachTable, rec) == 192 && kAttachMax < kNoRec);

#ifdef KAOS_HW_FLAW_ATTACH_NO_FLUSH
inline constexpr bool kFlawNoFlush = true; // the test's control
#else
inline constexpr bool kFlawNoFlush = false;
#endif
#ifdef KAOS_HW_FLAW_FLUSH_UNCACHED
inline constexpr bool kFlawCached = true; // every page is maintained
#else
inline constexpr bool kFlawCached = false;
#endif
#ifdef KAOS_HW_FLAW_SAME_ADDRESS
inline constexpr bool kFlawSameAddress = true; // a device is given the CPU's address
#else
inline constexpr bool kFlawSameAddress = false;
#endif

template <class P> class Attachments
{
  public:
	using W = typename P::W;
	using F = typename P::F;
	using Vm = vm::Vm<P>;
	using Status = obj::Status;
	using Pfn = mem::Pfn;

	// A record and `pages` slots of the pool, for the pages of `memory`, on which the caller gives
	// it a reference if this is OK. LIMIT: no room.
	static uint32_t reserve(StreamSlot& s, const vm::ObjRef& memory, uint32_t pages, uint64_t& id)
	{
		const uint32_t owner = owner_of(s);
		Pfn spare = mem::kNoPfn;
		uint32_t r = KAOS_OK;
		for (;;) {
			{
				const Guard g(&s.header.lock, obj::kRankObject);
				r = s.table == 0 ? put_table(s, spare) : uint32_t{KAOS_OK};
				if (s.table != 0) {
					r = place(*table(s), memory, pages, id, spare);
				}
			}
			if (r != vm::kAgain) {
				break;
			}
			spare = Vm::frame_take(owner); // outside the lock, for the table or the pool
			if (spare == mem::kNoPfn) {
				return KAOS_NO_MEMORY;
			}
		}
		if (spare != mem::kNoPfn) {
			Vm::frame_give(owner, spare);
		}
		return r;
	}

	// The record of `id` if it is in `state`, else null. The lock is held, or the record is the
	// caller's.
	static AttachRec* find(StreamSlot& s, uint64_t id, AttachState state)
	{
		if (s.table == 0 || (id & 0xFF) >= kAttachMax) {
			return nullptr;
		}
		AttachRec& r = table(s)->rec[id & 0xFF];
		return r.state == state && r.generation == id >> 8 ? &r : nullptr;
	}

	// One step of the loans of a record that is being made: `at` its first page in this step, and
	// the device's addresses of the `n` it lent. The pages are the device's when it returns.
	static uint32_t lend_step(StreamSlot& s, AttachRec& r, vm::MemorySlot& m, uint64_t first,
	                          uint64_t* addresses, uint32_t& at, uint32_t& n)
	{
		at = r.done;
		const uint32_t want = r.pages - r.done < kLoanStep ? r.pages - r.done : kLoanStep;
		const uint32_t status = Vm::loan(
		    m, first + at, want, [&](Pfn p) { return in_reach(s.reach, p); },
		    [&](uint32_t i, Pfn p) {
			    *slot(s, r.pool_first + at + i) = p;
			    addresses[i] = device_address(s.reach, p);
		    },
		    n);
		r.done = uint16_t(r.done + n);
		if (status == KAOS_OK && !coherent(s) && !kFlawNoFlush) {
			for (uint32_t i = 0; i < n; i++) { // the zeroes of a new page among it (K.43)
				if (cached(s, r.pool_first + at + i)) {
					crucible::cache::flush(page(s, r.pool_first + at + i), mem::kPageSize);
				}
			}
			crucible::io_full_fence();
		}
		return status;
	}
	// It is made.
	static void publish(StreamSlot& s, AttachRec& r)
	{
		const Guard g(&s.header.lock, obj::kRankObject);
		r.state = AttachState::Attached;
		s.attaches++;
		loaned(s, r.pages);
	}
	// One step of the end of a record that is the caller's. `keep`: what the device wrote is still
	// wanted. True: it is over, and the record is free.
	static bool end_step(StreamSlot& s, AttachRec& r, bool keep)
	{
		const uint32_t n = r.done < kLoanStep ? r.done : kLoanStep,
		               from = r.pool_first + r.done - n;
		if (keep && n != 0 && !coherent(s)) {
			crucible::io_full_fence();
			for (uint32_t i = 0; i < n; i++) {
				if (cached(s, from + i)) {
					crucible::cache::flush(page(s, from + i), mem::kPageSize);
				}
			}
			crucible::full_fence();
		}
		for (uint32_t i = 0; i < n; i++) {
			mem::unloan<F>(*slot(s, from + i));
		}
		const vm::ObjRef memory = memory_of(r);
		Vm::unloaned(memory, n);
		r.done = uint16_t(r.done - n);
		if (r.done != 0) {
			return false;
		}
		{
			const Guard g(&s.header.lock, obj::kRankObject);
			AttachTable& t = *table(s);
			const uint8_t me = uint8_t(&r - t.rec);
			uint8_t* link = &t.first;
			while (*link != me) {
				link = &t.rec[*link].next;
			}
			*link = r.next;
			t.used--;
			t.pool_used -= r.pages;
			if (r.state == AttachState::Ending) {
				s.attaches--;
				loaned(s, uint64_t{0} - r.pages);
			}
			r.state = AttachState::Free;
		}
		Vm::let_go(memory);
		return true;
	}

	// One step of the end of them all, once no pin is left; the header's cursor says where. True:
	// the table is gone too.
	static bool teardown_step(StreamSlot& s)
	{
		if (s.table == 0) {
			return true;
		}
		AttachTable& t = *table(s);
		for (uint64_t& i = s.header.cursor; i < kAttachMax; i++) {
			AttachRec& r = t.rec[i];
			if (r.state != AttachState::Free) {
				if (r.state == AttachState::Attached) {
					r.state = AttachState::Ending;
				}
				(void)end_step(s, r, true);
				return false;
			}
		}
		const uint32_t owner = owner_of(s);
		for (const uint64_t p : t.pool) {
			if (p != 0) {
				Vm::frame_give(owner, Pfn(p));
			}
		}
		Vm::frame_give(owner, Pfn(s.table));
		s.table = 0;
		return true;
	}

	// ---- A death (§4.8): the frames stay on loan, and the records say which they are.
	// -------------

	static bool holds_any(const StreamSlot& s) { return s.table != 0 && table(s)->used != 0; }
	// One step of letting go of the memories, once no pin is left. True: `pages` are on loan still,
	// for nobody, and the frames of the table are charged to nobody.
	static bool orphan_step(StreamSlot& s, uint64_t& pages)
	{
		AttachTable& t = *table(s);
		uint64_t& i = s.header.cursor;
		for (uint32_t n = 0; i < kAttachMax; i++) {
			AttachRec& r = t.rec[i];
			if (r.state == AttachState::Free) {
				continue;
			}
			if (n++ == kLoanStep) {
				return false;
			}
			Vm::unloaned(memory_of(r), r.done);
			Vm::let_go(memory_of(r));
		}
		pages = 0;
		for (const AttachRec& r : t.rec) {
			pages += r.state != AttachState::Free ? r.done : 0;
		}
		int64_t frames = 1;
		for (const uint64_t p : t.pool) {
			frames += p != 0;
		}
		P::charge_frames(owner_of(s), -frames);
		return true;
	}
	static AttachTable& table_at(Pfn p) { return *static_cast<AttachTable*>(W::table_frame(p)); }
	// One step of the end of a dead stream's loans, its device stopped. True: the table is gone.
	static bool release_step(Pfn at)
	{
		AttachTable& t = table_at(at);
		uint32_t n = 0;
		for (AttachRec& r : t.rec) {
			for (; r.state != AttachState::Free && r.done != 0; r.done--, n++) {
				if (n == obj::kStepUnits) {
					return false;
				}
				const uint32_t i = r.pool_first + r.done - 1u;
				mem::unloan<F>(
				    static_cast<Pfn*>(W::table_frame(t.pool[i / kPoolSlots]))[i % kPoolSlots]);
			}
		}
		for (const uint64_t p : t.pool) {
			if (p != 0) {
				Vm::frame_give(0, Pfn(p));
			}
		}
		Vm::frame_give(0, at);
		return true;
	}

	// One step of the maintenance of bytes of an attachment: `at` of `length` are done. A record
	// under the lock keeps its frames.
	static void sync_step(StreamSlot& s, const AttachRec& r, uint64_t offset, uint64_t length,
	                      uint64_t direction, uint64_t& at)
	{
		const uint64_t end = length - at < kSyncStep ? length : at + kSyncStep;
		if (direction == KAOS_SYNC_AFTER_DEVICE_WRITE) {
			crucible::io_full_fence();
		}
		while (at < end) {
			const uint64_t byte = offset + at, in = byte % mem::kPageSize;
			const uint64_t n = mem::kPageSize - in < end - at ? mem::kPageSize - in : end - at;
			const auto i = uint32_t(r.pool_first + byte / mem::kPageSize);
			at += n;
			if (!cached(s, i)) {
				continue;
			}
			const auto* p = static_cast<const std::byte*>(page(s, i)) + in;
			if (direction == KAOS_SYNC_TO_DEVICE) {
				crucible::cache::clean(p, n);
			} else {
				crucible::cache::flush(p, n);
			}
		}
		if (direction == KAOS_SYNC_AFTER_DEVICE_WRITE) {
			crucible::full_fence();
		} else {
			crucible::io_full_fence();
		}
	}

	static bool coherent(const StreamSlot& s) { return (s.flags & kStreamNoncoherent) == 0; }
	static vm::ObjRef memory_of(const AttachRec& r)
	{
		return {r.memory, uint8_t(obj::Kind::memory), {}, r.memory_gen};
	}

  private:
	using Guard = obj::TicketGuard<W>;

	static uint32_t owner_of(const StreamSlot& s)
	{
		return W::load32(&s.header.owner, sync::Order::relaxed);
	}
	// Under the stream's lock; read without it.
	static void loaned(StreamSlot& s, uint64_t n)
	{
		W::store(&s.pages_loaned, W::load(&s.pages_loaned, sync::Order::relaxed) + n,
		         sync::Order::relaxed);
	}
	static AttachTable* table(const StreamSlot& s)
	{
		return static_cast<AttachTable*>(W::table_frame(s.table));
	}
	static Pfn* slot(const StreamSlot& s, uint32_t i)
	{
		return static_cast<Pfn*>(W::table_frame(table(s)->pool[i / kPoolSlots])) + i % kPoolSlots;
	}
	// Not of the attribute pool, which no cache has anything of, nor has the kernel an address for.
	static bool cached(const StreamSlot& s, uint32_t i)
	{
		return kFlawCached || mem::meta<F>(*slot(s, i)).pool_of() != mem::Pool::Attr;
	}
	static void* page(const StreamSlot& s, uint32_t i) { return W::table_frame(*slot(s, i)); }

	static bool holds(const kaos_reach_win& w, Pfn p)
	{
		return mem::pa_of(p) >= w.phys_lo && mem::pa_of(p) + (mem::kPageSize - 1) <= w.phys_hi;
	}
	static bool in_reach(const Reach& r, Pfn p)
	{
		return (r.nwin > 0 && holds(r.win[0], p)) || (r.nwin > 1 && holds(r.win[1], p));
	}
	static uint64_t device_address(const Reach& r, Pfn p)
	{
		return mem::pa_of(p) -
		       (kFlawSameAddress ? 0 : r.win[holds(r.win[0], p) ? 0 : 1].bus_offset);
	}

	static uint32_t put_table(StreamSlot& s, Pfn& spare)
	{
		if (spare == mem::kNoPfn) {
			return vm::kAgain;
		}
		s.table = std::exchange(spare, mem::kNoPfn);
		table(s)->first = kNoRec;
		return KAOS_OK;
	}
	// Under the lock. First fit, along the records in the order of their slots. kAgain: a frame of
	// the pool is wanted.
	static uint32_t place(AttachTable& t, const vm::ObjRef& memory, uint32_t pages, uint64_t& id,
	                      Pfn& spare)
	{
		uint32_t free = 0;
		while (free < kAttachMax && t.rec[free].state != AttachState::Free) {
			free++;
		}
		uint32_t at = 0;
		uint8_t* link = &t.first;
		while (*link != kNoRec && t.rec[*link].pool_first < at + pages) {
			at = t.rec[*link].pool_first + uint32_t{t.rec[*link].pages};
			link = &t.rec[*link].next;
		}
		if (free == kAttachMax || at + pages > kStreamPoolPages) {
			return KAOS_LIMIT;
		}
		for (uint32_t f = at / kPoolSlots; f <= (at + pages - 1) / kPoolSlots; f++) {
			if (t.pool[f] == 0) {
				if (spare == mem::kNoPfn) {
					return vm::kAgain;
				}
				t.pool[f] = std::exchange(spare, mem::kNoPfn);
			}
		}
		AttachRec& r = t.rec[free];
		r.memory = memory.index;
		r.memory_gen = memory.gen;
		r.generation++;
		r.pool_first = uint16_t(at);
		r.pages = uint16_t(pages);
		r.done = 0;
		r.state = AttachState::Making;
		r.next = *link;
		*link = uint8_t(free);
		t.used++;
		t.pool_used += pages;
		id = uint64_t{r.generation} << 8 | free;
		return KAOS_OK;
	}
};

} // namespace kaos::core::hw
