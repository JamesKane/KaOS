// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Who waits for whom among a team's loopers (LLD-04.3 §4.7). W is the system below: its atomics
// and a lock. The models run this code.
//
// Only a thread that is about to sleep comes here. It leaves a record, and goes from record to
// record along what each one waits for. Records change under the lock alone; what an edge says is
// looked at when the walk comes to it, because a thread that was just woken may not have taken its
// record away yet.
#pragma once

#include <cstdint>
#include <kaos/sync/order.hpp>

namespace BPrivate {

// The states of a reply slot, in the low bits of its word; the rest counts the thread's waits.
enum SlotState : uint32_t { kIdle, kWaiting, kDetached, kFilling, kAnswered, kDeadlock };
inline constexpr uint32_t kSlotStates = 7;
constexpr SlotState slot_state(uint32_t word)
{
	return SlotState(word & kSlotStates);
}
constexpr uint32_t with_state(uint32_t word, SlotState state)
{
	return (word & ~kSlotStates) | state;
}

// What the walk reads of a looper.
struct WaitLooper {
	uint64_t owner = 0;  // the thread that holds its lock
	uint64_t thread = 0; // its own thread
	uint64_t ended = 0;  // 1: that thread has ended
};

enum class WaitKind : uint8_t { lock, reply, end };

struct WaitRecord {
	WaitKind kind;
	bool forever;
	uint32_t word;        // reply: (serial, kWaiting)
	const WaitLooper* on; // whose lock, whose answer, whose end
	uint32_t* slot;       // reply
	uint64_t thread;      // who waits
	const void* looper;   // for a report
	WaitRecord* next;     // the table's
	WaitRecord* via;      // the walk's
};

struct WaitFlaws {
	bool unlinked = false;    // the thread sleeps before its record is stored
	bool blind = false;       // an edge is believed without a look at what it is about
	bool no_detached = false; // a request that was let out of hand still counts as the looper's
};

// What a cycle is made of.
struct WaitCycle {
	const WaitRecord* first = nullptr; // this thread's; then along `via`
	bool forever = true;               // nobody in it has a time limit
	bool reply = false;
};

template <class W, WaitFlaws F = {}> class WaitTable
{
	using Order = kaos::sync::Order;

  public:
	// Before the sleep. `told(cycle)` is called under the table's lock if the thread closes a
	// cycle; the records are there until it returns. If nobody in it has a time limit and somebody
	// waits for an answer, that one is told: its slot gets kDeadlock.
	template <class Told> void begin(WaitRecord& r, Told&& told)
	{
		W::lock(&lock_);
		if (!F.unlinked) {
			link(r);
		}
		const WaitCycle cycle = walk(r);
		if (cycle.first != nullptr) {
			if (cycle.forever && cycle.reply) {
				refuse(r);
			}
			told(cycle);
		}
		W::unlock(&lock_);
	}
	// After it.
	void end(WaitRecord& r)
	{
		W::lock(&lock_);
		for (WaitRecord** at = &first_; *at != nullptr; at = &(*at)->next) {
			if (*at == &r) {
				*at = r.next;
				count_--;
				break;
			}
		}
		W::unlock(&lock_);
	}

  private:
	void link(WaitRecord& r)
	{
		r.next = first_;
		first_ = &r;
		count_++;
	}
	WaitRecord* of(uint64_t thread) const
	{
		WaitRecord* r = first_;
		while (r != nullptr && r->thread != thread) {
			r = r->next;
		}
		return r;
	}
	// The thread that `r` waits for; 0: it does not have to wait any more.
	static uint64_t leads_to(const WaitRecord& r)
	{
		switch (r.kind) {
		case WaitKind::lock: {
			const uint64_t owner = W::load(&r.on->owner, Order::acquire);
			return owner == r.thread ? 0 : owner;
		}
		case WaitKind::reply:
			if (!F.blind) {
				const uint32_t word = W::load32(r.slot, Order::acquire);
				if (word != r.word && !(F.no_detached && slot_state(word) == kDetached)) {
					return 0;
				}
			}
			return W::load(&r.on->thread, Order::acquire);
		case WaitKind::end:
			if (!F.blind && W::load(&r.on->ended, Order::acquire) != 0) {
				return 0;
			}
			return W::load(&r.on->thread, Order::acquire);
		}
		return 0;
	}
	WaitCycle walk(WaitRecord& self)
	{
		WaitCycle c{.first = &self};
		WaitRecord* r = &self;
		for (uint32_t n = 0; n <= count_; n++) {
			c.forever = c.forever && r->forever;
			c.reply = c.reply || r->kind == WaitKind::reply;
			const uint64_t next = leads_to(*r);
			if (next == 0) {
				return {};
			}
			if (next == self.thread) {
				r->via = nullptr;
				return c;
			}
			r->via = of(next);
			r = r->via;
			if (r == nullptr) {
				return {};
			}
		}
		return {}; // a cycle that this thread hangs from: whoever closed it has seen it
	}
	static void refuse(WaitRecord& self)
	{
		WaitRecord* r = &self;
		while (r->kind != WaitKind::reply) {
			r = r->via;
		}
		if (W::cas32(r->slot, r->word, with_state(r->word, kDeadlock), Order::acq_rel)) {
			W::wake(r->slot);
		}
	}

	uint64_t lock_ = 0;
	WaitRecord* first_ = nullptr;
	uint32_t count_ = 0;
};

} // namespace BPrivate
