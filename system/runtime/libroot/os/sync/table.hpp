// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Objects by number (LLD-04.4 §3): bits 0-15 of an id are the place, 16-30 the generation, from 1.
// The places are in chunks that are made when needed and never freed, so a place can be looked at
// without a lock; its count of calls keeps the object while they are in it, and the last frees it.
#pragma once

#include "benaphore.hpp"

namespace kaos::root::sync {

template <class S, class T, uint32_t kChunkPlaces = 64, uint32_t kMost = 65535> class Table
{
  public:
	static constexpr uint32_t kPlaces = kMost;
	static constexpr uint32_t kGenerations = 32767;

	struct Place {
		uint64_t state = 0; // calls in it, 32 bits; phase, 2; generation, 15
		uint64_t object = 0;
		uint32_t next_free = kNone;
	};
	struct Chunk {
		Place places[kChunkPlaces];
	};

	// The object's number, or 0: no place. `more` makes a chunk, or null.
	template <class More> int32_t add(T* object, More&& more)
	{
		const Held<S> held(&lock_);
		uint32_t at = first_free_;
		if (at != kNone) {
			Place& p = *place(at);
			first_free_ = p.next_free;
			last_free_ = first_free_ == kNone ? kNone : last_free_;
		} else {
			if (used_ == kPlaces) {
				return 0;
			}
			at = used_;
			if (at % kChunkPlaces == 0) {
				Chunk* const c = more();
				if (c == nullptr) {
					return 0;
				}
				S::store(&chunks_[at / kChunkPlaces], reinterpret_cast<uint64_t>(c),
				         Order::release);
			}
			S::store32(&used_, at + 1, Order::release);
		}
		Place& p = *place(at);
		S::store(&p.object, reinterpret_cast<uint64_t>(object), Order::relaxed);
		const uint64_t was = S::fetch_add(&p.state, kLive - kFree, Order::release);
		return int32_t((generation(was) + 1) << 16 | at);
	}

	// Then the object stays until leave(). Null: no such number; and then too the caller may be the
	// last in an object that is gone, and must free `gone`.
	T* enter(int32_t id, T*& gone)
	{
		gone = nullptr;
		Place* const p = id > 0 ? place(uint32_t(id) & 0xFFFF) : nullptr;
		if (p == nullptr) {
			return nullptr;
		}
		const uint64_t s = S::fetch_add(&p->state, 1, Order::acquire);
		if ((s & kPhase) == kLive && generation(s) + 1 == uint32_t(id) >> 16) {
			return reinterpret_cast<T*>(S::load(&p->object, Order::relaxed));
		}
		gone = leave(id);
		return nullptr;
	}
	// What the caller must free now, if it was the last in an object that is gone.
	[[nodiscard]] T* leave(int32_t id)
	{
		const uint32_t at = uint32_t(id) & 0xFFFF;
		Place& p = *place(at);
		uint64_t s = S::fetch_add(&p.state, UINT64_MAX, Order::acq_rel) - 1;
		if ((s & (kPhase | kCalls)) != kDying) {
			return nullptr;
		}
		auto* const object = reinterpret_cast<T*>(S::load(&p.object, Order::relaxed));
		const uint32_t next = (generation(s) + 1) % kGenerations;
		if (!S::cas(&p.state, s, uint64_t{next} << 34 | kFree, Order::acq_rel) &&
		    !S::kFlaws.freed_twice) {
			return nullptr; // one with an old number came by, and its leave() sees to it
		}
		const Held<S> held(&lock_);
		p.next_free = kNone;
		if (last_free_ == kNone) {
			first_free_ = at;
		} else {
			place(last_free_)->next_free = at;
		}
		last_free_ = at;
		return object;
	}
	// By one that is in it. True for the first: nobody enters any more.
	bool remove(int32_t id)
	{
		Place& p = *place(uint32_t(id) & 0xFFFF);
		for (;;) {
			const uint64_t s = S::load(&p.state, Order::relaxed);
			if ((s & kPhase) != kLive) {
				return false;
			}
			if (S::cas(&p.state, s, s + (kDying - kLive), Order::acq_rel)) {
				return true;
			}
		}
	}
	// The number at that place now, 0 for none, -1 behind the last.
	int32_t at(uint32_t index) const
	{
		if (index >= S::load32(&used_, Order::acquire)) {
			return -1;
		}
		const uint64_t s = S::load(&place(index)->state, Order::relaxed);
		return (s & kPhase) == kLive ? int32_t((generation(s) + 1) << 16 | index) : 0;
	}

  private:
	static constexpr uint32_t kNone = UINT32_MAX;
	static constexpr uint64_t kCalls = 0xFFFF'FFFF, kPhase = uint64_t{3} << 32;
	static constexpr uint64_t kFree = 0, kLive = uint64_t{1} << 32, kDying = uint64_t{2} << 32;

	static uint32_t generation(uint64_t state) { return uint32_t(state >> 34); }
	Place* place(uint32_t index) const
	{
		if (index >= kPlaces) {
			return nullptr;
		}
		auto* const c =
		    reinterpret_cast<Chunk*>(S::load(&chunks_[index / kChunkPlaces], Order::acquire));
		return c != nullptr ? &c->places[index % kChunkPlaces] : nullptr;
	}

	uint64_t chunks_[kPlaces / kChunkPlaces + 1] = {};
	alignas(8) uint32_t lock_ = 0;
	alignas(8) uint32_t used_ = 0;
	uint32_t first_free_ = kNone, last_free_ = kNone;
};

} // namespace kaos::root::sync
