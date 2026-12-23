// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One side of a pair of rings between two domains (LLD-02.9 §4.10), for ring.cpp and ringpeer.cpp.
//
// Each side has one sealed memory that only it writes: page 0 is the producer region of the ring it
// fills, page 1 the consumer region of the ring it empties. The other side maps it read-only.
// Each side sleeps on a wait set with two sources: its own signal, which the other side's bell
// raises, and its own bell's manager, which tells of the other side's end.
#pragma once

#include "p1.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/ring/ring.hpp>

namespace p1 {

enum RingWord : u32 { kDoor }; // the peer's start words: an endpoint that takes its half

inline constexpr u64 kSlots = 32, kSlotSize = 16, kFormat = 0x50494E47; // "PING"
inline constexpr u64 kMessages = 10'000;
inline constexpr u64 kAlone = 3'000; // the first so many go one at a time

// What lib/ring asks of the hardware.
struct UserWorld {
	using Order = kaos::sync::Order;
	static u64* at(const void* p) { return static_cast<u64*>(const_cast<void*>(p)); }
	static constexpr int gnu(Order o)
	{
		return o == Order::relaxed   ? __ATOMIC_RELAXED
		       : o == Order::acquire ? __ATOMIC_ACQUIRE
		       : o == Order::release ? __ATOMIC_RELEASE
		       : o == Order::acq_rel ? __ATOMIC_ACQ_REL
		                             : __ATOMIC_SEQ_CST;
	}
	static u64 load(const void* p, Order o) { return __atomic_load_n(at(p), gnu(o)); }
	static void store(void* p, u64 v, Order o) { __atomic_store_n(at(p), v, gnu(o)); }
	static u64 fetch_add(void* p, u64 v, Order o) { return __atomic_fetch_add(at(p), v, gnu(o)); }
	static u64 exchange(void* p, u64 v, Order o) { return __atomic_exchange_n(at(p), v, gnu(o)); }
	static u64 fetch_max(void* p, u64 v, Order o) { return __atomic_fetch_max(at(p), v, gnu(o)); }
	static void fence([[maybe_unused]] Order o)
	{
#ifndef KAOS_RING_FLAW_NO_FENCE
		__atomic_thread_fence(gnu(o));
#endif
	}
	static void lock(void*) {}
	static void unlock(void*) {}
	static void signal(unsigned) {}
	static void assert_failed(const char*, int, const char* what) { check(false, what); }
	static void copy(void* to, const void* from, std::size_t n)
	{
		for (std::size_t i = 0; i < n; i += 8) {
			*at(static_cast<std::byte*>(to) + i) = *at(static_cast<const std::byte*>(from) + i);
		}
	}
};
static_assert(kaos::sync::RingWorld<UserWorld>);

struct Message {
	u64 seq;
	u64 value;
};
constexpr u64 question(u64 seq)
{
	return seq * 0x9E37'79B9'7F4A'7C15 ^ seq >> 7;
}

using Out = kaos::ring::Producer<UserWorld>;
using In = kaos::ring::Consumer<UserWorld>;
inline constexpr u64 kBell = 1; // the bit of its signal

struct Side {
	kaos_handle_t memory = 0, signal = 0, set = 0, manager = 0;
	kaos_handle_t ringer = 0; // the other side's bell
	std::byte* mine = nullptr;
	const std::byte* theirs = nullptr;
	u64 sleeps = 0, rings = 0;
	bool peer_gone = false;

	static u64 made(kaos_sysret r)
	{
		if (r.status != KAOS_OK) {
			give_up("a half of the pair cannot be made");
		}
		return r.r1;
	}
	// This half, and the two handles for the other side: its bell, and a view of the memory.
	void make(kaos_handle_t (&give)[2])
	{
		memory = made(call(KAOS_SYS_MEM_CREATE, 2));
		const u64 at = map(memory, 0, 2, kReadWrite);
		if (at == 0) {
			give_up("no memory");
		}
		mine = reinterpret_cast<std::byte*>(at);
		check(Out::format(mine, kPage, kSlotSize, kSlots, kFormat) &&
		          In::format(mine + kPage, kPage),
		      "a format");
		(void)made(call(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, memory));
		signal = made(call(KAOS_SYS_SIGNAL_CREATE));
		set = made(call(KAOS_SYS_WAITSET_CREATE));
		const kaos_sysret b = call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal, kBell);
		manager = made(b);
		(void)made(call(KAOS_SYS_WAITSET_WATCH, set, signal, kBell, KAOS_KIND_SIGNAL));
		(void)made(
		    call(KAOS_SYS_WAITSET_WATCH, set, manager, KAOS_WS_PEER_GONE, KAOS_KIND_DOORBELL));
		give[0] = b.r2;
		give[1] =
		    made(call(KAOS_SYS_CAP_COPY, memory, u32{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT));
	}
	// The other half's two handles.
	void take(kaos_handle_t bell, kaos_handle_t view)
	{
		ringer = bell;
		const u64 at = map(view, 0, 2, KAOS_PROT_READ);
		if (at == 0) {
			give_up("the other half cannot be mapped");
		}
		theirs = reinterpret_cast<const std::byte*>(at);
		check(map(view, 0, 2, kReadWrite) == 0, "the other half can be written");
		close(view);
	}
	Out out() const
	{
		auto r = Out::attach(mine, kPage, theirs + kPage, kPage, kSlotSize, kFormat);
		if (!r) {
			give_up("no ring to fill");
		}
		return *r;
	}
	In in() const
	{
		auto r = In::attach(mine + kPage, kPage, theirs, kPage, kSlotSize, kFormat);
		if (!r) {
			give_up("no ring to empty");
		}
		return *r;
	}
	void ring()
	{
		rings++;
		check(call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, ringer).status == KAOS_OK, "a ring");
	}
	void sleep()
	{
		sleeps++;
		kaos_wait_event e[2];
		const kaos_sysret n = call(KAOS_SYS_WAITSET_WAIT, set, reinterpret_cast<u64>(e), 2);
		check(n.status == KAOS_OK && n.r1 != 0, "a wait");
		for (u64 i = 0; i < n.r1 && i < 2; i++) {
			peer_gone = peer_gone || e[i].cookie == KAOS_KIND_DOORBELL;
		}
	}
	// Asks `messages` questions, the first `alone` one at a time; how many answers came, each once
	// and in order.
	u64 ask(u64 messages, u64 alone)
	{
		Out to = out();
		In from = in();
		u64 asked = 0, answered = 0;
		while (answered < messages && !peer_gone) {
			const u64 window = answered < alone ? 1 : ~u64{0};
			const u64 space = to.space(), ready = from.ready();
			u64 n = 0;
			for (; n < space && asked + n < messages && asked + n - answered < window; n++) {
				const Message q{asked + n, question(asked + n)};
				to.put(n, &q);
			}
			asked += n;
			for (u64 i = 0; i < ready; i++) {
				Message a{};
				from.get(i, &a);
				check(a.seq == answered + i && a.value == ~question(a.seq), "an answer");
			}
			answered += ready;
			if (n + ready != 0) {
				const bool room = ready != 0 && from.release(ready), news = n != 0 && to.publish(n);
				if (room || news) {
					ring();
				}
				continue;
			}
			if (from.prepare_wait(1) == kaos::ring::Wait::sleep) {
				sleep();
			}
			from.end_wait();
		}
		check(!from.broken() && !to.broken(), "a broken ring");
		return answered;
	}
	// Answers every message until the other side lets go of its bell; how many.
	u64 answer()
	{
		using kaos::ring::Wait;
		Out to = out();
		In from = in();
		u64 answered = 0;
		while (!peer_gone) {
			const u64 space = to.space(), ready = from.ready();
			u64 n = 0;
			for (; n < ready && n < space; n++) {
				Message a{};
				from.get(n, &a);
				check(a.seq == answered + n && a.value == question(a.seq), "a message");
				a.value = ~a.value;
				to.put(n, &a);
			}
			if (n != 0) {
				answered += n;
				const bool room = from.release(n), news = to.publish(n);
				if (room || news) {
					ring();
				}
			} else if (ready != 0) {
				if (to.prepare_wait(1) == Wait::sleep) {
					sleep();
				}
				to.end_wait();
			} else {
				if (from.prepare_wait(1) == Wait::sleep) {
					sleep();
				}
				from.end_wait();
			}
		}
		check(!from.broken() && !to.broken(), "a broken ring");
		return answered;
	}
	void end()
	{
		unmap(reinterpret_cast<u64>(mine), 2);
		unmap(reinterpret_cast<u64>(theirs), 2);
		for (const kaos_handle_t h : {set, manager, signal, memory}) {
			if (h != 0) {
				close(h);
			}
		}
	}
};

} // namespace p1
