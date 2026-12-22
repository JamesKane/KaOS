// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Handles and the capability table (LLD-02.3 §3.3-§3.5, §4.3, §4.9): the table half of the
// capability operations. A domain's table is two levels of frames, a directory of 512 leaf
// frame numbers and leaves of 128 32-byte slots, grown a leaf at a time and never shrunk while
// the domain lives. Slot 0 is never issued.
//
// THE SLOT IS A SEQLOCK WITH w0 AS ITS SEQUENCE. Writers hold the table lock. resolve() takes
// none: it reads w0 (acquire), w1 and w2 (relaxed), fences (acquire) and re-reads w0, retrying
// once. Install fills w1-w3 after a release fence and publishes w0 with release; close
// publishes a new w0 (release) before anything else may change. attenuate stores a smaller w2
// under the same w0: a reader sees the old or the new rights, both the handle's at some instant.
//
// What is not here: the pin that ends a lookup, the references and counted rights of install
// and close, destroy. kernel.hpp composes them: lookup = resolve + try_pin; cap_close = close,
// then pin, release and destroy after the unlock.
#pragma once

#include "kaos/object/debug.hpp"
#include "kaos/object/flaws.hpp"
#include "kaos/object/object.hpp"
#include "kaos/sync/world.hpp"

#include <concepts>
#include <cstdint>

namespace kaos::object {

using sync::Order;

// ---- §3.3 handles ----------------------------------------------------------------------------
constexpr u64 make_handle(u64 slot_gen, u32 slot)
{
	return slot_gen << kHandleSlotBits | slot;
}
constexpr u32 handle_slot(u64 h)
{
	return u32(h & ((u64{1} << kHandleSlotBits) - 1));
}
constexpr u64 handle_gen(u64 h)
{
	return h >> kHandleSlotBits;
}

// ---- §3.4 the table slot ---------------------------------------------------------------------
struct TableSlot {
	u64 w0, w1, w2, w3;
};
static_assert(sizeof(TableSlot) == kTableSlotBytes);
static_assert(kLeafSlots * sizeof(TableSlot) == 4096);

enum class SlotState : u8 { empty = 0, live = 1, reserved = 2, retired = 3 };
inline constexpr u64 kSlotGenMask = (u64{1} << kSlotGenBits) - 1;
inline constexpr u64 kObjGenMask = (u64{1} << kGenBits) - 1;
constexpr u64 make_w0(u64 slot_gen, u8 kind, SlotState st)
{
	return (slot_gen & kSlotGenMask) | u64{kind} << 40 | u64(st) << 48;
}
constexpr u64 w0_gen(u64 w0)
{
	return w0 & kSlotGenMask;
}
constexpr u8 w0_kind(u64 w0)
{
	return u8(w0 >> 40);
}
constexpr SlotState w0_state(u64 w0)
{
	return SlotState(u8(w0 >> 48));
}

// ---- §3.5, §3.6 the table --------------------------------------------------------------------
// The Domain body's table fields (§3.6). `dir` is the directory frame (0 before the domain is
// made); the world reaches frames through the direct map.
struct CapTable {
	u64 dir = 0;
	u16 free_head = 0, free_tail = 0; // the FIFO of free slots, linked through w3
	u16 leaves = 0;
	bool shut = false;        // under the lock: its domain is at its end, and nothing more goes in
	u32 domain = 0;           // whose frames these are, once it is made; 0: nobody's
	alignas(64) u64 lock = 0; // rank 30 (§7.1); a World lock word
};

// The frames a table is built of. The kernel's world takes a zeroed frame and reaches it through
// the direct map; 0: none. A world with table_frame_charge(domain, n) is told what a named
// domain's table takes and gives back (LLD-02.4 §4.14).
template <class W>
concept TableWorld = sync::World<W> && requires(u64 frame) {
	{ W::table_frame_alloc() } -> std::same_as<u64>;
	{ W::table_frame(frame) } -> std::same_as<void*>;
	{ W::table_frame_free(frame) } -> std::same_as<void>;
};

// A world may narrow kSlotGenMax for the retirement test (§8.1).
template <class W> consteval u64 slot_gen_max_of()
{
	if constexpr (requires { W::slot_gen_max; }) {
		return W::slot_gen_max;
	} else {
		return kSlotGenMax;
	}
}

namespace detail {

template <TableWorld W> void charge_frames(const CapTable& t, std::int64_t n)
{
	if constexpr (requires { W::table_frame_charge(t.domain, n); }) {
		if (t.domain != 0) {
			W::table_frame_charge(t.domain, n);
		}
	}
}

template <TableWorld W> TableSlot* slot_ptr(const CapTable& t, u32 s)
{
	const u64 dir = t.dir;
	if (dir == 0) {
		return nullptr;
	}
	auto* d = static_cast<u64*>(W::table_frame(dir));
	const u64 leaf =
	    W::load(&d[s / kLeafSlots], Order::acquire); // published by the grower's release
	if (leaf == 0) {
		return nullptr;
	}
	return static_cast<TableSlot*>(W::table_frame(leaf)) + s % kLeafSlots;
}

// The table lock is held. A slot index from the FIFO, growing a leaf when it is empty; 0 with
// `full` set at 65 535 slots, 0 alone when no frame could be had.
template <TableWorld W> u32 pop_free(CapTable& t, bool& full)
{
	full = false;
	if (t.free_head == 0) {
		if (t.leaves == kDirEntries) {
			full = true;
			return 0;
		}
		const u64 f = W::table_frame_alloc();
		if (f == 0) {
			return 0;
		}
		auto* leaf = static_cast<TableSlot*>(W::table_frame(f));
		const u32 first = u32(t.leaves) * kLeafSlots;
		for (u32 i = 0; i < kLeafSlots; i++) { // generations start at 1; slot 0 is never issued
			const bool zero = first + i == 0;
			W::store(&leaf[i].w0, make_w0(1, 0, zero ? SlotState::retired : SlotState::empty),
			         Order::relaxed);
			W::store(&leaf[i].w1, 0, Order::relaxed);
			W::store(&leaf[i].w2, 0, Order::relaxed);
			W::store(&leaf[i].w3, 0, Order::relaxed);
		}
		auto* d = static_cast<u64*>(W::table_frame(t.dir));
		W::store(&d[t.leaves], f, Order::release); // lock-free readers find the leaf from here
		t.leaves++;
		charge_frames<W>(t, 1);
		for (u32 i = first == 0 ? 1 : 0; i < kLeafSlots; i++) {
			const u32 s = first + i;
			if (t.free_tail) {
				W::store(&slot_ptr<W>(t, t.free_tail)->w3, s, Order::relaxed);
			} else {
				t.free_head = u16(s);
			}
			t.free_tail = u16(s);
		}
	}
	const u32 s = t.free_head;
	TableSlot* p = slot_ptr<W>(t, s);
	t.free_head = u16(W::load(&p->w3, Order::relaxed));
	if (t.free_head == 0) {
		t.free_tail = 0;
	}
	return s;
}

template <TableWorld W> void push_free(CapTable& t, u32 s, TableSlot* p)
{
	W::store(&p->w3, 0, Order::relaxed);
	if (t.free_tail) {
		W::store(&slot_ptr<W>(t, t.free_tail)->w3, s, Order::relaxed);
	} else {
		t.free_head = u16(s);
	}
	t.free_tail = u16(s);
}

// The table lock is held: the live slot `h` names, or the status for why not.
template <TableWorld W> Status locked_slot(const CapTable& t, u64 h, TableSlot*& out, u64& w0)
{
	const u32 s = handle_slot(h);
	if (s == 0 || s >= kTableSlots) {
		return Status::bad_handle;
	}
	TableSlot* p = slot_ptr<W>(t, s);
	if (!p) {
		return Status::bad_handle;
	}
	w0 = W::load(&p->w0, Order::relaxed);
	const u64 hg = handle_gen(h), sg = w0_gen(w0);
	if (hg < sg) {
		return Status::revoked;
	}
	if (hg > sg || w0_state(w0) != SlotState::live) {
		return Status::bad_handle;
	}
	out = p;
	return Status::ok;
}

// The table lock is held: slot `s`, taken off the free list, names (kind, index, gen).
template <TableWorld W>
u64 fill_slot(CapTable& t, u32 s, u8 kind, u32 index, u64 gen, u32 rights, u64 koid)
{
	TableSlot* p = slot_ptr<W>(t, s);
	const u64 sg = w0_gen(W::load(&p->w0, Order::relaxed)); // moved on by the last close
	if constexpr (table_flaws_of<W>().install_w0_first) {
		W::store(&p->w0, make_w0(sg, kind, SlotState::live), Order::release);
	}
	W::fence(Order::release);
	W::store(&p->w1, gen & kObjGenMask, Order::relaxed);
	W::store(&p->w2, u64{rights} << 32 | index, Order::relaxed);
	W::store(&p->w3, koid, Order::relaxed);
	W::store(&p->w0, make_w0(sg, kind, SlotState::live), Order::release);
	return make_handle(sg, s);
}

} // namespace detail

// The directory frame, at domain creation. no_memory if no frame.
template <TableWorld W> Status table_init(CapTable& t)
{
	t = CapTable{};
	t.dir = W::table_frame_alloc(); // zeroed: no leaf yet
	return t.dir ? Status::ok : Status::no_memory;
}

// Every frame back, at the domain's reap (§4.12), when nothing can look the table up.
template <TableWorld W> void table_release(CapTable& t)
{
	if (t.dir == 0) {
		return;
	}
	auto* d = static_cast<u64*>(W::table_frame(t.dir));
	for (u32 i = 0; i < t.leaves; i++) {
		W::table_frame_free(W::load(&d[i], Order::relaxed));
	}
	W::table_frame_free(t.dir);
	detail::charge_frames<W>(t, -(std::int64_t{t.leaves} + 1));
	const bool shut = t.shut;
	t = CapTable{};
	t.shut = shut;
}

// From here on table_install answers revoked: a cap_copy that found the domain live may be on its
// way still.
template <TableWorld W> void table_shut(CapTable& t)
{
	lock_ranked<W>(&t.lock, kRankTable);
	t.shut = true;
	W::unlock(&t.lock);
}

// ---- §4.3 resolve: a lookup up to the pin ------------------------------------------------------
struct Resolved {
	u8 kind;
	u32 index; // into the kind's arena
	u64 gen;   // the object generation the handle names
	u32 rights;
	u64 koid;
};

// `kind` 0 accepts any kind (cap_copy's source). Statuses in Athanor's order: the handle
// (bad_handle, revoked), then the rights (no_rights); the caller pins.
template <TableWorld W> Status resolve(const CapTable& t, u64 h, u8 kind, u32 need, Resolved& out)
{
	const u32 s = handle_slot(h);
	if (s == 0 || s >= kTableSlots) {
		return Status::bad_handle; // the null handle, bits 16-23
	}
	TableSlot* p = detail::slot_ptr<W>(t, s);
	if (!p) {
		return Status::bad_handle; // leaf not allocated
	}
	const u64 hg = handle_gen(h);
	for (int tries = 0; tries < 2; tries++) {
		const u64 w0 = W::load(&p->w0, Order::acquire);
		const u64 sg = w0_gen(w0);
		if (hg < sg) {
			return Status::revoked; // closed since
		}
		if (hg > sg || w0_state(w0) != SlotState::live) {
			return Status::bad_handle;
		}
		const u64 w1 = W::load(&p->w1, Order::relaxed);
		const u64 w2 = W::load(&p->w2, Order::relaxed);
		const u64 w3 = W::load(&p->w3, Order::relaxed);
		W::fence(Order::acquire);
		if constexpr (!table_flaws_of<W>().lookup_no_reread) {
			if (W::load(&p->w0, Order::relaxed) != w0) {
				continue; // changed under us: once more
			}
		}
		if (kind != 0 && w0_kind(w0) != kind) {
			return Status::bad_handle;
		}
		const u32 rights = u32(w2 >> 32);
		if (need & ~rights) {
			return Status::no_rights;
		}
		out = {w0_kind(w0), u32(w2), w1 & kObjGenMask, rights, w3};
		return Status::ok;
	}
	return Status::revoked; // closed twice in a row while we read: treat as closed
}

// cap_info's part that needs no pin (§4.9): kind, rights and koid of a live slot.
template <TableWorld W> Status table_info(const CapTable& t, u64 h, Resolved& out)
{
	return resolve<W>(t, h, 0, 0, out);
}

// ---- §4.9 the table writers ------------------------------------------------------------------

// A new handle for (kind, index, gen) with `rights`. limit at 65 535 slots; no_memory if a leaf
// could not be had.
template <TableWorld W>
Status table_install(CapTable& t, u8 kind, u32 index, u64 gen, u32 rights, u64 koid, u64& h)
{
	lock_ranked<W>(&t.lock, kRankTable);
	if (t.shut) {
		W::unlock(&t.lock);
		return Status::revoked;
	}
	bool full;
	const u32 s = detail::pop_free<W>(t, full);
	if (s == 0) {
		W::unlock(&t.lock);
		return full ? Status::limit : Status::no_memory;
	}
	h = detail::fill_slot<W>(t, s, kind, index, gen, rights, koid);
	W::unlock(&t.lock);
	return Status::ok;
}

// ---- Reserved slots (LLD-02.2 §4.3) ------------------------------------------------------------

// Tops `slots` up to `want`; what it got stays if it fails, with table_install's statuses.
template <TableWorld W> Status table_reserve(CapTable& t, u32* slots, u32& count, u32 want)
{
	if (count >= want) {
		return Status::ok;
	}
	Status st = Status::ok;
	lock_ranked<W>(&t.lock, kRankTable);
	while (count < want) {
		bool full;
		const u32 s = detail::pop_free<W>(t, full);
		if (s == 0) {
			st = full ? Status::limit : Status::no_memory;
			break;
		}
		TableSlot* p = detail::slot_ptr<W>(t, s);
		W::store(&p->w0, make_w0(w0_gen(W::load(&p->w0, Order::relaxed)), 0, SlotState::reserved),
		         Order::release);
		slots[count++] = s;
	}
	W::unlock(&t.lock);
	return st;
}
template <TableWorld W> void table_unreserve(CapTable& t, const u32* slots, u32& count)
{
	if (count == 0) {
		return;
	}
	lock_ranked<W>(&t.lock, kRankTable);
	while (count != 0) {
		const u32 s = slots[--count];
		TableSlot* p = detail::slot_ptr<W>(t, s);
		W::store(&p->w0, make_w0(w0_gen(W::load(&p->w0, Order::relaxed)), 0, SlotState::empty),
		         Order::release);
		detail::push_free<W>(t, s, p);
	}
	W::unlock(&t.lock);
}
// What a reserved slot is to name.
struct Named {
	u8 kind;
	u32 index;
	u64 gen;
	u32 rights;
	u64 koid;
};
// Uses the last `n` of `slots` for `what`, whose references move to the handles. Cannot fail.
template <TableWorld W>
void table_fill(CapTable& t, const u32* slots, u32& count, const Named* what, u32 n, u64* handles)
{
	if (n == 0) {
		return;
	}
	KAOS_WORLD_ASSERT(W, count >= n);
	lock_ranked<W>(&t.lock, kRankTable);
	for (u32 i = 0; i < n; i++) {
		handles[i] = detail::fill_slot<W>(t, slots[--count], what[i].kind, what[i].index,
		                                  what[i].gen, what[i].rights, what[i].koid);
	}
	W::unlock(&t.lock);
}

// cap_close's table half: empties the slot (its generation moves on, so `h` and every copy of
// it by value are stale), and says what it named, for the caller to release after (§4.9).
// With `destroy`, a handle without the DESTROY right is refused no_rights and left open.
template <TableWorld W> Status table_close(CapTable& t, u64 h, bool destroy, Resolved& closed)
{
	lock_ranked<W>(&t.lock, kRankTable);
	TableSlot* p;
	u64 w0;
	if (Status st = detail::locked_slot<W>(t, h, p, w0); st != Status::ok) {
		W::unlock(&t.lock);
		return st;
	}
	const u64 w2 = W::load(&p->w2, Order::relaxed);
	if (destroy && !(u32(w2 >> 32) & kRightDestroy)) {
		W::unlock(&t.lock);
		return Status::no_rights;
	}
	closed = {w0_kind(w0), u32(w2), W::load(&p->w1, Order::relaxed) & kObjGenMask, u32(w2 >> 32),
	          W::load(&p->w3, Order::relaxed)};
	const u64 next = w0_gen(w0) + (table_flaws_of<W>().close_keeps_generation ? 0 : 1);
	const bool retire = next >= slot_gen_max_of<W>();
	W::store(&p->w0, make_w0(next, 0, retire ? SlotState::retired : SlotState::empty),
	         Order::release);
	if (!retire) {
		detail::push_free<W>(t, handle_slot(h), p);
	}
	W::unlock(&t.lock);
	return Status::ok;
}

// cap_attenuate's table half: the rights become `rights & mask`; a mask that asks for a right
// the handle lacks is refused no_rights. `dropped` gets the rights given up (for a counted
// right's side_release, after the unlock); `named`, if given, what the slot names.
template <TableWorld W>
Status table_attenuate(CapTable& t, u64 h, u32 mask, u32& dropped, Resolved* named = nullptr)
{
	lock_ranked<W>(&t.lock, kRankTable);
	TableSlot* p;
	u64 w0;
	if (Status st = detail::locked_slot<W>(t, h, p, w0); st != Status::ok) {
		W::unlock(&t.lock);
		return st;
	}
	const u64 w2 = W::load(&p->w2, Order::relaxed);
	const u32 rights = u32(w2 >> 32);
	if (mask & ~rights) {
		W::unlock(&t.lock);
		return Status::no_rights;
	}
	dropped = rights & ~mask;
	if (named) {
		*named = {w0_kind(w0), u32(w2), W::load(&p->w1, Order::relaxed) & kObjGenMask, mask,
		          W::load(&p->w3, Order::relaxed)};
	}
	W::store(&p->w2, u64{mask} << 32 | u32(w2), Order::relaxed);
	W::unlock(&t.lock);
	return Status::ok;
}

} // namespace kaos::object
