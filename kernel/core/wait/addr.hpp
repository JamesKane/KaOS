// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// addr_wait and addr_wake (LLD-02.9 §4.7): sleep while a word of memory has a value.
//
// THE KEY of a word is the memory that has it, that memory's generation, and where in it the word
// is; so it is the same through every mapping, in every domain, and a new memory in an old one's
// slot has other keys. Waiters are the threads themselves, in buckets by the key's hash.
//
// The word is compared and the thread queued under the bucket's lock, which a waker takes after
// it has stored: it finds the thread, or the thread found the new value. The mapping is held from
// the word's translation to the thread's place in the queue.
//
// A bucket is in the order of arrival, and its waiters are numbered so, each number once in the
// system. A wake that needs more than one step remembers whom it looks at next; if that one has
// left, it starts again at the head, and it never goes beyond who had come when it began.
#pragma once

#include "../vm/vm.hpp"
#include "wait.hpp"

#include <bit>

namespace kaos::core::wait {

inline constexpr uint32_t kBucketsMin = 256, kBucketsMax = 65'536;
inline constexpr uint32_t kWakeUnits = 64; // waiters a wake looks at in a step; a model's fewer
inline constexpr uint32_t kAbsent = 0xFFFF'FFF2; // not a status: the word's page must come

struct alignas(64) WaitBucket {
	uint32_t lock; // rank 40
	Idx head;      // through queue_next and queue_prev
	Idx tail;
	uint32_t count;
	uint64_t last; // the number of the latest: arrivals << 16 | the bucket's
	uint8_t reserved[40];
};
static_assert(sizeof(WaitBucket) == 64);

struct Buckets {
	WaitBucket* at;
	uint32_t count; // a power of two
	uint64_t secret;
};
constexpr uint32_t bucket_count(uint32_t threads)
{
	const uint32_t n = std::bit_ceil(threads / 2);
	return n < kBucketsMin ? kBucketsMin : n > kBucketsMax ? kBucketsMax : n;
}

// Where a wake is between its steps. All zero: at its start, or, after a step, done.
struct Scan {
	uint64_t seq;  // the next waiter's number
	uint64_t last; // the newest it is for
	Idx thread;    // that waiter
	uint32_t woken;
};

struct AddrFlaws {
	bool compare_unlocked = false; // the word is read before the bucket is locked
	bool key_without_gen = false;
	bool resume_blind = false; // a wake whose next waiter has left takes itself to be done
};
template <class W> consteval AddrFlaws addr_flaws_of()
{
	if constexpr (requires { W::addr_flaws; }) {
		return W::addr_flaws;
	} else {
		AddrFlaws f{};
#ifdef KAOS_ADDR_FLAW_COMPARE_UNLOCKED
		f.compare_unlocked = true;
#endif
#ifdef KAOS_ADDR_FLAW_KEY_WITHOUT_GEN
		f.key_without_gen = true;
#endif
#ifdef KAOS_ADDR_FLAW_RESUME_BLIND
		f.resume_blind = true;
#endif
		return f;
	}
}

template <class P>
concept AddrPlatform = sched::SchedPlatform<P> && requires {
	{ P::wait_buckets() } -> std::same_as<Buckets&>;
};

template <AddrPlatform P, class S = sched::Scheduler<P>, class M = vm::Vm<P>> class AddrWait
{
  public:
	using W = typename P::W;
	using Order = sync::Order;
	using DomainSlot = object::DomainSlot;

	static void init()
	{
		S::register_queue(
		    sched::kQueueAddress,
		    {.expire = expire, .unlink = unlink, .lock = [](uint64_t ref) -> uint32_t& {
			     return P::wait_buckets().at[uint32_t(ref)].lock;
		     }});
	}

	// kWaits: `t` is in a bucket, and the caller blocks it. kAbsent: nothing happened.
	static uint32_t wait(ThreadSlot& t, DomainSlot& d, uint64_t va, uint32_t expected,
	                     uint64_t deadline)
	{
		if constexpr (kForeign) {
			if (P::foreign_word(d, va, nullptr)) {
				uint32_t early = 0;
				if (!P::foreign_word(d, va, &early)) {
					return KAOS_BAD_ADDRESS;
				}
				return queue(t, foreign_key(d, va), expected, deadline, [&] {
					uint32_t now = ~expected; // gone since: the thread looks again
					return P::foreign_word(d, va, &now) ? now : ~expected;
				});
			}
		}
		return M::at_word(d, va, [&](const auto& w) -> uint32_t {
			return w.word == nullptr
			           ? kAbsent
					   : queue(t, key_of(w, va), expected, deadline, [&] { return read(w.word); });
		});
	}

	// One step of a wake of `count` waiters, 0: all. On OK it is done if at.seq is 0.
	static uint32_t wake(DomainSlot& d, uint64_t va, uint64_t count, Scan& at)
	{
		Key key{};
		bool foreign = false;
		if constexpr (kForeign) {
			foreign = P::foreign_word(d, va, nullptr);
			if (uint32_t any = 0; foreign && !P::foreign_word(d, va, &any)) {
				return KAOS_BAD_ADDRESS;
			}
			key = foreign ? foreign_key(d, va) : key;
		}
		if (const uint32_t s = foreign ? uint32_t{KAOS_OK}
		                               : M::at_word(d, va,
		                                            [&](const auto& w) -> uint32_t {
			                                            key = key_of(w, va);
			                                            return KAOS_OK;
		                                            });
		    s != KAOS_OK) {
			return s;
		}
		const uint32_t n = bucket_of(key);
		WaitBucket& b = P::wait_buckets().at[n];
		Idx woken = kNull;
		{
			const Guard g(&b.lock, obj::kRankObject);
			const bool resumed = at.seq != 0;
			if (!resumed) {
				at.last = b.last;
			}
			Idx i = b.head;
			if (resumed && number(thread_at(at.thread)) == at.seq) {
				i = at.thread;
			} else if (resumed && kFlaws.resume_blind) {
				i = kNull;
			}
			at.seq = 0;
			Idx* end = &woken;
			for (uint32_t k = 0; i != kNull && (count == 0 || at.woken < count); k++) {
				ThreadSlot& t = thread_at(i);
				if (number(t) > at.last) {
					break;
				}
				if (k == units()) {
					at.seq = number(t);
					at.thread = i;
					break;
				}
				const Idx next = t.queue_next;
				if (t.wait_cookie == key.word && t.wait_key2 == key.gen) {
					take(b, t);
					complete(t, KAOS_OK);
					*end = i;
					end = &t.queue_next;
					at.woken++;
				}
				i = next;
			}
		}
		while (woken != kNull) {
			ThreadSlot& t = thread_at(woken);
			woken = t.queue_next;
			t.queue_next = kNull;
			S::wake(t);
		}
		return KAOS_OK;
	}
	// Everyone, for the kernel: a thread's exit word (LLD-02.5 §4.10).
	static void wake_all(DomainSlot& d, uint64_t va)
	{
		Scan at{};
		while (wake(d, va, 0, at) == KAOS_OK && at.seq != 0) {
		}
	}

  private:
	using Threads = sched::Threads<P>;
	using Guard = obj::TicketGuard<W>;
	static constexpr AddrFlaws kFlaws = addr_flaws_of<W>();
	static consteval uint32_t units()
	{
		if constexpr (requires { W::wake_units; }) {
			return W::wake_units;
		} else {
			return kWakeUnits;
		}
	}

	struct Key {
		uint64_t word; // the memory's index << 40 | the word's in it
		uint64_t gen;
	};
	static ThreadSlot& thread_at(Idx i) { return Threads::thread_at(i); }
	static uint32_t read(const uint32_t* w) { return W::load32(w, Order::relaxed); }

	// libsys-host alone (LLD-12.2 §4.5): a word of the program's that the kernel has not mapped.
	// foreign_word(d, va, nullptr) says whether `va` is outside the kernel's mappings; with
	// somewhere to put it, it reads the word, and is false if nothing is there.
	static constexpr bool kForeign = requires(DomainSlot& d, uint32_t* p) {
		{ P::foreign_word(d, uint64_t{}, p) } -> std::same_as<bool>;
	};
	static Key foreign_key(const DomainSlot& d, uint64_t va)
	{
		return {va, d.header.koid | uint64_t{1} << 63}; // no memory has such a generation
	}

	// The compare and the place in the queue, under the bucket's lock.
	template <class Read>
	static uint32_t queue(ThreadSlot& t, const Key& key, uint32_t expected, uint64_t deadline,
	                      Read&& now)
	{
		const uint32_t n = bucket_of(key);
		WaitBucket& b = P::wait_buckets().at[n];
		const uint32_t early = kFlaws.compare_unlocked ? now() : 0;
		const Guard g(&b.lock, obj::kRankObject);
		if ((kFlaws.compare_unlocked ? early : now()) != expected || deadline == 1) {
			return KAOS_WOULD_BLOCK;
		}
		if (deadline > 1 && deadline <= P::now_ns()) {
			return KAOS_TIMED_OUT;
		}
		const Idx me = Threads::index_of(t.header);
		t.wait_cookie = key.word;
		t.wait_key2 = key.gen;
		b.last = (b.last | 0xFFFF) + 1 | n;
		W::store(&t.wait_result, b.last, Order::relaxed);
		t.queue_next = kNull;
		t.queue_prev = b.tail;
		(b.tail != kNull ? thread_at(b.tail).queue_next : b.head) = me;
		b.tail = me;
		b.count++;
		S::wait_join(t, sched::queue_ref(sched::kQueueAddress, n), 0, sched::WaitKind::Restartable,
		             deadline == 0 ? time::kNever : deadline);
		return kWaits;
	}

	template <class At> static Key key_of(const At& w, uint64_t va)
	{
		const uint64_t in_page = va % mem::kPageSize / sizeof(uint32_t);
		return {uint64_t{w.index} << 40 | w.page * (mem::kPageSize / sizeof(uint32_t)) | in_page,
		        kFlaws.key_without_gen ? 0 : w.gen};
	}
	static uint32_t bucket_of(const Key& k)
	{
		const Buckets& b = P::wait_buckets();
		uint64_t x = k.word ^ std::rotl(k.gen, 23) ^ b.secret;
		x = (x ^ x >> 30) * 0xBF58'476D'1CE4'E5B9; // splitmix64's
		x = (x ^ x >> 27) * 0x94D0'49BB'1331'11EB;
		return uint32_t(x ^ x >> 31) & (b.count - 1);
	}
	// 0: in no bucket. Also of a slot whose thread has gone, or is another now.
	static uint64_t number(const ThreadSlot& t) { return W::load(&t.wait_result, Order::relaxed); }
	static void take(WaitBucket& b, ThreadSlot& t)
	{
		(t.queue_prev != kNull ? thread_at(t.queue_prev).queue_next : b.head) = t.queue_next;
		(t.queue_next != kNull ? thread_at(t.queue_next).queue_prev : b.tail) = t.queue_prev;
		t.queue_next = t.queue_prev = kNull;
		b.count--;
		W::store(&t.wait_result, 0, Order::relaxed);
		S::wait_leave(t);
	}
	static void complete(ThreadSlot& t, uint64_t status)
	{
		crucible::Frame& f = Threads::saved(t).frame;
		answer(f, status);
		if constexpr (requires { P::answered(uint64_t{}, uint64_t{}, f); }) {
			P::answered(crucible::frame_call_number(f), 0, f);
		}
	}

	static bool leave(ThreadSlot& t, uint64_t ref, const uint64_t* serial)
	{
		WaitBucket& b = P::wait_buckets().at[uint32_t(ref)];
		const Guard g(&b.lock, obj::kRankObject);
		if (W::load(&sched::wait_record(t).blocked_ref, Order::relaxed) != ref ||
		    (serial != nullptr && sched::wait_record(t).wait_serial != *serial)) {
			return false; // whoever took it off wakes it
		}
		take(b, t);
		return true;
	}
	// Every wait here can be made again.
	static bool unlink(ThreadSlot& t, uint64_t ref, sched::Ends /*ends*/)
	{
		return leave(t, ref, nullptr);
	}
	static void expire(ThreadSlot& t, uint64_t ref, uint64_t serial)
	{
		if (leave(t, ref, &serial)) {
			complete(t, KAOS_TIMED_OUT);
			S::wake(t);
		}
	}
};

} // namespace kaos::core::wait
