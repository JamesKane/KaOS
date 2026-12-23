// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What each kind supplies to the object kernel (LLD-02.3 §5.3), as one table of hooks by kind:
// a kind's own code fills its entry before the first object of it is made. An entry left alone
// is a kind with no counted right and nothing to tear down, whose body is poisoned at the end.
#pragma once

#include <cstdint>
#include <kaos/object/kernel.hpp>
#include <kaos/object/profile.hpp>

namespace kaos::core::object {

namespace obj = kaos::object;
using obj::ObjectHeader;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

inline constexpr uint64_t kBodyPoison = 0xdead'0b1e'dead'0b1eull;

struct KindOps {
	uint32_t counted_right = 0;
	uint32_t* (*side)(ObjectHeader&) = nullptr; // with counted_right
	void (*on_side_zero)(ObjectHeader&) = nullptr;
	void (*on_kill)(ObjectHeader&) = nullptr;
	bool (*teardown_small)(ObjectHeader&) = nullptr; // with teardown_step
	bool (*teardown_step)(ObjectHeader&) = nullptr;
	// After a step that did not end it: true if it is not to be queued until whoever it waits for
	// calls reclaim_again(). Decided together with that one.
	bool (*teardown_waits)(ObjectHeader&) = nullptr;
	// A kind with one handle and no references or pins (ReplyToken): the handle for `gen` closed.
	void (*on_close)(ObjectHeader&, uint64_t gen) = nullptr;
};
// The Domain kind's own (§3.6, §4.13), M5.threads'.
struct DomainOps {
	obj::CapTable* (*table)(ObjectHeader&) = nullptr;
	bool (*live)(ObjectHeader&) = nullptr;
	obj::Status (*charge)(ObjectHeader&, uint32_t) = nullptr;
	void (*uncharge)(ObjectHeader&, uint32_t) = nullptr;
};

template <class W> struct Kinds {
	static constexpr uint32_t kSlots = 48;
	static inline constinit KindOps ops[kSlots]{};
	static inline constinit DomainOps domain{};
	// The wait sets' (LLD-02.9 §4.8): part of the teardown of every kind that can be watched.
	static inline constinit void (*source_ends)(ObjectHeader&) = nullptr;
	// Also theirs: marks a domain reaped, and tells who watches it.
	static inline constinit void (*domain_reaped)(ObjectHeader&) = nullptr;

	static uint8_t kind_of(ObjectHeader& o)
	{
		return obj::meta_kind(W::load32(&o.meta, sync::Order::relaxed));
	}
	static KindOps& of(ObjectHeader& o) { return ops[kind_of(o)]; }

	static uint32_t counted_right(uint8_t kind) { return ops[kind].counted_right; }
	static uint32_t* side(ObjectHeader& o) { return of(o).side(o); }
	static void on_side_zero(ObjectHeader& o)
	{
		if (auto* f = of(o).on_side_zero) {
			f(o);
		}
	}
	static void on_kill(ObjectHeader& o)
	{
		if (auto* f = of(o).on_kill) {
			f(o);
		}
	}
	static bool close_unshared(uint8_t kind, ObjectHeader& o, uint64_t gen)
	{
		auto* f = ops[kind].on_close; // by the handle's kind: such a header may never be made
		if (f != nullptr) {
			f(o, gen);
		}
		return f != nullptr;
	}
	static bool teardown_small(ObjectHeader& o)
	{
		auto* f = of(o).teardown_small;
		return f == nullptr || f(o);
	}
	static bool teardown_step(ObjectHeader& o)
	{
		auto* f = of(o).teardown_step;
		return f == nullptr || f(o);
	}
	static bool teardown_waits(ObjectHeader& o)
	{
		auto* f = of(o).teardown_waits;
		return f != nullptr && f(o);
	}
	static uint32_t body_words(uint8_t kind)
	{
		const int s = obj::arena_slot(obj::Kind(kind));
		return s < 0 ? 0 : (obj::kRules[s].slot_bytes - obj::kHeaderBytes) / 8;
	}
	static void scrub(ObjectHeader& o)
	{
		auto* body =
		    reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(&o) + obj::kHeaderBytes);
		for (uint32_t i = 0, n = body_words(kind_of(o)); i < n; i++) {
			W::store(&body[i], kBodyPoison, sync::Order::relaxed);
		}
	}
	// No Domain until its kind arrives: not live, no table, and nothing can be charged to it.
	static obj::CapTable* domain_table(ObjectHeader& o)
	{
		return domain.table ? domain.table(o) : nullptr;
	}
	static bool domain_live(ObjectHeader& o) { return domain.live && domain.live(o); }
	static obj::Status charge(ObjectHeader& o, uint32_t n)
	{
		return domain.charge ? domain.charge(o, n) : obj::Status::invalid;
	}
	static void uncharge(ObjectHeader& o, uint32_t n)
	{
		if (domain.uncharge) {
			domain.uncharge(o, n);
		}
	}
};

} // namespace kaos::core::object
