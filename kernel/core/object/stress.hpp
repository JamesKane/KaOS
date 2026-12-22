// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The M4 self-test's work (LLD-02.3 §8.3): cores create, pin, copy, destroy and reuse objects of
// every kind at once, in one shared table. Each object made is published in its kind's cell; the
// core that takes it out of the cell ends it, while others may be reading it. A pinned object
// must keep its body, whatever happens to it; an ended one must never be reached by its handle.
// The kernel runs this on its harts with the debug checks on, the host tests on threads.
#pragma once

#include "kinds.hpp"

namespace kaos::core::object {

struct StressCore {
	obj::KoidBlock* koids = nullptr;
	uint64_t seq = 0;
	uint64_t creates = 0, pins = 0, gone = 0, reclaim_steps = 0;
	uint64_t ended_pinned = 0;         // objects that ended while this core held them
	uint64_t seen[obj::kArenaCount]{}; // handles peek found, by kind
	const char* failed = nullptr;      // the first check that failed
	uint8_t failed_kind = 0;
};

template <class W> class Stress
{
  public:
	using Order = sync::Order;
	using K = Kinds<W>;
	using Kernel = obj::Kernel<W, K>;
	static constexpr uint32_t kAll =
	    obj::kRightGrant | obj::kRightDestroy | obj::kRightInspect | obj::kRightManage;

	constexpr explicit Stress(Kernel& k) : k_(k) {}

	// One core, before the others start. False: no frame for the table.
	bool begin()
	{
		// A Memory and a Lease take three steps to tear down, so they go through the reclaim
		// queues; the rest end at once.
		for (obj::Kind slow : {obj::Kind::memory, obj::Kind::lease}) {
			K::ops[uint8_t(slow)] = {.teardown_small = small, .teardown_step = step};
		}
		for (uint32_t i = 0; i < obj::kArenaCount; i++) { // boot's own objects
			before_[i] = in_use(obj::kArenaKinds[i]);
		}
		return obj::table_init<W>(table_) == obj::Status::ok;
	}

	// Every kind once, on core `me`.
	void round(uint32_t me, StressCore& c)
	{
		for (uint32_t i = 0; i < obj::kArenaCount; i++) {
			// Another core's object stays pinned across this core's work, so its end often falls
			// to this core's unpin.
			typename Kernel::Pinned held;
			peek(uint32_t((i * 7 + me + c.seq) % obj::kArenaCount), held, c);
			one(i, c);
			if (held.obj != nullptr) {
				if (obj::generation(W::load(&held.obj->state, Order::relaxed)) != held.gen) {
					c.ended_pinned++;
				}
				check_body(held, c);
				held.reset();
			}
			stale(i, c);
			obj::step_end<W>();
		}
		while (k_.reclaim_run_one(me)) {
			c.reclaim_steps++;
			obj::step_end<W>();
		}
	}

	// One core, after the others are done: ends what is left and checks that every slot came
	// back to its arena.
	void end(StressCore& c)
	{
		for (uint32_t i = 0; i < obj::kArenaCount; i++) {
			if (const uint64_t h = W::exchange(&cell_[i], 0, Order::acq_rel); h != 0) {
				finish(i, h, c);
			}
		}
		for (uint32_t core = 0; core < k_.cores; core++) {
			while (k_.reclaim_run_one(core)) {
				c.reclaim_steps++;
			}
		}
		obj::step_end<W>();
		obj::table_release<W>(table_);
		for (uint32_t i = 0; i < obj::kArenaCount; i++) {
			const obj::Kind kind = obj::kArenaKinds[i];
			if (in_use(kind) != before_[i]) {
				fail(c, "a slot was lost", uint8_t(kind));
			}
			K::ops[uint8_t(kind)] = {};
		}
	}

  private:
	static void fail(StressCore& c, const char* what, uint8_t kind)
	{
		if (c.failed == nullptr) {
			c.failed = what;
			c.failed_kind = kind;
		}
	}
	static uint64_t* body(ObjectHeader& o) { return reinterpret_cast<uint64_t*>(&o + 1); }
	// Body words: 0 the teardown steps left, 1 a mark (its low byte the kind), 2 its complement.
	static bool small(ObjectHeader& o) { return W::load(body(o), Order::relaxed) <= 1; }
	static bool step(ObjectHeader& o)
	{
		const uint64_t left = W::load(body(o), Order::relaxed);
		W::store(body(o), left > 0 ? left - 1 : 0, Order::relaxed);
		return left <= 1;
	}
	void check_body(typename Kernel::Pinned& p, StressCore& c)
	{
		if (K::body_words(p.kind) < 3) {
			return; // a header alone
		}
		const uint64_t mark = W::load(&body(*p.obj)[1], Order::relaxed);
		if (mark != ~W::load(&body(*p.obj)[2], Order::relaxed) || uint8_t(mark) != p.kind) {
			fail(c, "a body changed under a pin", p.kind);
		}
	}

	void one(uint32_t i, StressCore& c)
	{
		const uint8_t kind = uint8_t(obj::kArenaKinds[i]);
		const uint64_t mark = (++c.seq) << 8 | kind;
		uint64_t h = 0;
		const auto init = [&](ObjectHeader& o) {
			if (K::body_words(kind) >= 3) {
				W::store(&body(o)[0], K::ops[kind].teardown_step ? 3 : 0, Order::relaxed);
				W::store(&body(o)[1], mark, Order::relaxed);
				W::store(&body(o)[2], ~mark, Order::relaxed);
			}
		};
		if (k_.create(kind, 0, init, kAll, table_, *c.koids, h) != obj::Status::ok) {
			fail(c, "a create was refused", kind);
			return;
		}
		c.creates++;
		// Two pins of it at once, and a copy with fewer rights, closed again.
		{
			typename Kernel::Pinned a, b;
			if (k_.lookup(table_, h, kind, obj::kRightDestroy, a) != obj::Status::ok ||
			    k_.lookup(table_, h, kind, 0, b) != obj::Status::ok) {
				fail(c, "lookup of a live object", kind);
				return;
			}
			c.pins += 2;
			check_body(a, c);
		}
		if (kind != uint8_t(obj::Kind::reply_token) && kind != uint8_t(obj::Kind::stop)) {
			uint64_t copy = 0;
			if (k_.cap_copy(table_, h, obj::kRightGrant | obj::kRightInspect, 0, copy) !=
			        obj::Status::ok ||
			    k_.cap_attenuate(table_, copy, obj::kRightInspect) != obj::Status::ok ||
			    k_.cap_close(table_, copy, true) != obj::Status::no_rights ||
			    k_.cap_close(table_, copy, false) != obj::Status::ok) {
				fail(c, "copy, attenuate or close", kind);
			}
		}
		if (const uint64_t old = W::exchange(&cell_[i], h, Order::acq_rel); old != 0) {
			finish(i, old, c);
		}
	}

	// Ends the object of handle `h`, which only this core may close, while pinned: its body
	// stays until the pin goes.
	void finish(uint32_t i, uint64_t h, StressCore& c)
	{
		const uint8_t kind = uint8_t(obj::kArenaKinds[i]);
		typename Kernel::Pinned p;
		if (k_.lookup(table_, h, kind, 0, p) != obj::Status::ok) {
			fail(c, "lookup before the end", kind);
			return;
		}
		c.pins++;
		// A Domain's close never ends its record by DESTROY; dropping the last reference does.
		if (k_.cap_close(table_, h, true) != obj::Status::ok) {
			fail(c, "close with DESTROY", kind);
		}
		check_body(p, c);
		p.reset();
		if (k_.lookup(table_, h, kind, 0, p) == obj::Status::ok) {
			fail(c, "an ended object was reached", kind);
		}
	}

	uint32_t in_use(obj::Kind kind)
	{
		const obj::ArenaDesc& a = *k_.arena(uint8_t(kind));
		return a.hwm - 1 - a.free_count - a.retired;
	}

	// Whatever is published there, pinned; or already gone.
	void peek(uint32_t i, typename Kernel::Pinned& p, StressCore& c)
	{
		const uint64_t h = W::load(&cell_[i], Order::acquire);
		if (h != 0) {
			reach(h, i, p, c);
			c.seen[i] = h;
		}
	}
	// A handle peek saw up to a round ago: its object has mostly ended, and its slots serve others.
	void stale(uint32_t i, StressCore& c)
	{
		const uint32_t at = (i + obj::kArenaCount / 2) % obj::kArenaCount;
		if (c.seen[at] != 0) {
			typename Kernel::Pinned p;
			reach(c.seen[at], at, p, c);
		}
	}
	void reach(uint64_t h, uint32_t i, typename Kernel::Pinned& p, StressCore& c)
	{
		const uint8_t kind = uint8_t(obj::kArenaKinds[i]);
		const obj::Status s = k_.lookup(table_, h, 0, 0, p);
		if (s == obj::Status::ok) {
			c.pins++;
			if (p.kind != kind) {
				fail(c, "a handle reached another kind", kind);
			}
			check_body(p, c);
		} else {
			c.gone++;
			if (s != obj::Status::revoked) {
				fail(c, "a gone object's status", kind);
			}
		}
	}

	Kernel& k_;
	obj::CapTable table_{};
	uint64_t cell_[obj::kArenaCount]{};   // the published handle of each kind
	uint32_t before_[obj::kArenaCount]{}; // slots in use when it began
};

} // namespace kaos::core::object
