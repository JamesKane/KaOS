// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Threads by koid (LLD-10.1 §3.3), read without a lock: chunks of pairs that are never freed. A
// koid of 0 marks a free pair. Nothing here knows the kernel, so the host tests it.
#pragma once

#include <stdint.h>

namespace kaos::root {

#ifndef KAOS_ROOT_THREAD_PAIRS // the model checker's is small
#define KAOS_ROOT_THREAD_PAIRS 64
#endif

struct ThreadTable {
	static constexpr uint32_t kPairs = KAOS_ROOT_THREAD_PAIRS;
	static constexpr uint64_t kTaken = UINT64_MAX; // a pair being filled; no koid is this

	struct Pair {
		uint64_t koid = 0;
		void* record = nullptr;
	};
	struct Chunk {
		Pair pairs[kPairs] = {};
		Chunk* next = nullptr;
	};

	Chunk first;

	// `more` gives a zeroed chunk, or null; then the answer is false.
	bool add(uint64_t koid, void* record, Chunk* (*more)())
	{
		for (Chunk* c = &first;;) {
			for (Pair& p : c->pairs) {
				uint64_t none = 0;
				if (__atomic_compare_exchange_n(&p.koid, &none, kTaken, false, __ATOMIC_ACQUIRE,
				                                __ATOMIC_RELAXED)) {
					// Release: who reads this record sees that the pair was taken, too.
					__atomic_store_n(&p.record, record, __ATOMIC_RELEASE);
					__atomic_store_n(&p.koid, koid, __ATOMIC_RELEASE);
					return true;
				}
			}
			Chunk* next = __atomic_load_n(&c->next, __ATOMIC_ACQUIRE);
			if (next == nullptr) {
				Chunk* const made = more();
				if (made == nullptr) {
					return false;
				}
				// Lost to another thread: its chunk is used, and this one follows it.
				Chunk* at = c;
				while (!__atomic_compare_exchange_n(&at->next, &next, made, false, __ATOMIC_RELEASE,
				                                    __ATOMIC_ACQUIRE)) {
					at = next;
					next = nullptr;
				}
				next = __atomic_load_n(&c->next, __ATOMIC_ACQUIRE);
			}
			c = next;
		}
	}

	void remove(uint64_t koid)
	{
		for (Chunk* c = &first; c != nullptr; c = __atomic_load_n(&c->next, __ATOMIC_ACQUIRE)) {
			for (Pair& p : c->pairs) {
				if (__atomic_load_n(&p.koid, __ATOMIC_RELAXED) == koid) {
					__atomic_store_n(&p.koid, uint64_t{0}, __ATOMIC_RELEASE);
					return;
				}
			}
		}
	}

	void* find(uint64_t koid) const
	{
		for (const Chunk* c = &first; c != nullptr;
		     c = __atomic_load_n(&c->next, __ATOMIC_ACQUIRE)) {
			for (const Pair& p : c->pairs) {
				if (__atomic_load_n(&p.koid, __ATOMIC_ACQUIRE) != koid) {
					continue;
				}
				void* const record = __atomic_load_n(&p.record, __ATOMIC_RELAXED);
				__atomic_thread_fence(__ATOMIC_ACQUIRE);
#ifdef KAOS_ROOT_FLAW_NO_RECHECK
				return record;
#endif
				// The pair may have gone to another thread between the two reads.
				if (__atomic_load_n(&p.koid, __ATOMIC_RELAXED) == koid) {
					return record;
				}
			}
		}
		return nullptr;
	}

	// `see` gets each record. A thread that comes or goes meanwhile may be missed.
	template <class F> void each(F see) const
	{
		for (const Chunk* c = &first; c != nullptr;
		     c = __atomic_load_n(&c->next, __ATOMIC_ACQUIRE)) {
			for (const Pair& p : c->pairs) {
				const uint64_t koid = __atomic_load_n(&p.koid, __ATOMIC_ACQUIRE);
				if (koid != 0 && koid != kTaken) {
					see(__atomic_load_n(&p.record, __ATOMIC_RELAXED));
				}
			}
		}
	}
};

} // namespace kaos::root
