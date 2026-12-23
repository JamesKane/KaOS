// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the hardware objects leave to the reclaim threads (LLD-02.6 §4.3.1, §4.9): a lease that ends
// with children, a supply's end, and frames whose device is proved to have stopped. One queue for
// the machine: whichever core's thread comes first takes the next item, and nobody else runs that
// item meanwhile.
//
// AN ITEM is a WorkItem in its object. It is queued, or runs, or waits for the CHANGE TOKEN to move
// on, which it does when a lease becomes Clear or a supply is over. What moved while an item ran is
// not missed: the item says which token it had seen.
//
// An object's slot is given back only when its item is idle. A lease's teardown looks again until
// it is; a supply's, which may take as long as its deadline, is PARKED, and queued again by the
// thread that sees its item idle.
//
// Its lock is a leaf.
#pragma once

#include "slots.hpp"

#include <kaos/object/lock.hpp>

namespace kaos::core::hw {

enum class WorkAt : uint8_t { Idle, Queued, Running, Again, Waiting };
struct WorkList {
	uint32_t lock;
	uint32_t head, tail; // obj::reclaim_codes, by WorkItem::next
	uint32_t waiting;    // those that wait
	uint32_t proved;     // the frame of an AttachTable, by its `next`
	uint32_t reserved;
	uint64_t token;
};

template <class P> class Work
{
  public:
	using W = typename P::W;
	using Order = sync::Order;
	using Went = hwlife::Went;

	static inline constinit WorkList list{};

	static bool pending()
	{
		return W::load32(&list.head, Order::relaxed) != 0 ||
		       W::load32(&list.proved, Order::relaxed) != 0;
	}
	static uint64_t token() { return W::load(&list.token, Order::acquire); }

	// It is to run, once more if it runs now. Its object is there until it has.
	static void push(obj::ObjectHeader& o)
	{
		const Guard g(&list.lock, obj::kRankLeaf);
		push_locked(o);
	}
	static void changed()
	{
		const Guard g(&list.lock, obj::kRankLeaf);
		W::store(&list.token, W::load(&list.token, Order::relaxed) + 1, Order::release);
		while (list.waiting != 0) {
			push_locked(at(list.waiting));
		}
	}

	// The next to run, null: none; then what came of it, for as long as nobody else can have it.
	// done() says whether its object's teardown is to go on.
	static obj::ObjectHeader* take()
	{
		const Guard g(&list.lock, obj::kRankLeaf);
		const uint32_t c = list.head;
		if (c == 0) {
			return nullptr;
		}
		obj::ObjectHeader& o = at(c);
		WorkItem& i = item(o);
		W::store32(&list.head, i.next, Order::relaxed);
		if (i.next == 0) {
			list.tail = 0;
		}
		i.next = 0;
		i.at = uint8_t(WorkAt::Running);
		return &o;
	}
	static bool done(obj::ObjectHeader& o, Went went, uint64_t token)
	{
		const Guard g(&list.lock, obj::kRankLeaf);
		WorkItem& i = item(o);
		const bool again = i.at == uint8_t(WorkAt::Again);
		i.at = uint8_t(WorkAt::Idle);
		if (again || went == Went::On || (went == Went::Waits && token != list.token)) {
			push_locked(o);
		} else if (went == Went::Waits) {
			i.at = uint8_t(WorkAt::Waiting);
			i.next = std::exchange(list.waiting, code(o));
		} else {
			return std::exchange(i.parked, false);
		}
		return false;
	}

	static bool idle(obj::ObjectHeader& o)
	{
		const Guard g(&list.lock, obj::kRankLeaf);
		return item(o).at == uint8_t(WorkAt::Idle);
	}
	// False: it is idle. Else done() will say that it is.
	static bool park(obj::ObjectHeader& o)
	{
		const Guard g(&list.lock, obj::kRankLeaf);
		return item(o).parked = item(o).at != uint8_t(WorkAt::Idle);
	}

	// Tables of attachments whose frames are to be given back; `next` is a table's link.
	static void prove(uint32_t table, uint32_t& next)
	{
		const Guard g(&list.lock, obj::kRankLeaf);
		next = list.proved;
		W::store32(&list.proved, table, Order::relaxed);
	}
	template <class Next> static uint32_t take_proved(Next&& next_of)
	{
		const Guard g(&list.lock, obj::kRankLeaf);
		const uint32_t t = list.proved;
		if (t != 0) {
			W::store32(&list.proved, next_of(t), Order::relaxed);
		}
		return t;
	}

  private:
	using Guard = obj::TicketGuard<W>;

	static obj::ObjectHeader& at(uint32_t c)
	{
		return P::objects().header(uint8_t(c >> 24), c & 0xFF'FFFF);
	}
	static uint32_t code(obj::ObjectHeader& o)
	{
		return obj::reclaim_code(P::objects().kind_of(o), P::objects().index_of(o));
	}
	static WorkItem& item(obj::ObjectHeader& o)
	{
		return P::objects().kind_of(o) == uint8_t(obj::Kind::lease) ? lease_of(o).work
		                                                            : supply_of(o).work;
	}
	static void push_locked(obj::ObjectHeader& o)
	{
		WorkItem& i = item(o);
		switch (WorkAt(i.at)) {
		case WorkAt::Queued:
		case WorkAt::Again:
			return;
		case WorkAt::Running:
			i.at = uint8_t(WorkAt::Again);
			return;
		case WorkAt::Waiting: {
			uint32_t* link = &list.waiting;
			while (*link != code(o)) {
				link = &item(at(*link)).next;
			}
			*link = i.next;
			break;
		}
		case WorkAt::Idle:
			break;
		}
		i.at = uint8_t(WorkAt::Queued);
		i.next = 0;
		if (list.tail != 0) {
			item(at(list.tail)).next = code(o);
		} else {
			W::store32(&list.head, code(o), Order::relaxed);
		}
		list.tail = code(o);
	}
};

} // namespace kaos::core::hw
