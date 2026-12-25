// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The `Domain` slot (LLD-02.3 §3.6, §4.10, §4.13): the capability table, the address space, the
// domain tree, its threads and its counters. The record lives until its last reference; `life`
// is the domain's own, under the life lock (the header's `lock`, rank 20).
#pragma once

#include <crucible/space.hpp>
#include <cstddef>
#include <cstdint>
#include <kaos/abi/structs.h>
#include <kaos/object/handle_table.hpp>
#include <kaos/object/object.hpp>

namespace kaos::core::object {

enum class Life : std::uint8_t {
	live = KAOS_DOMAIN_LIVE,
	dying = KAOS_DOMAIN_DYING,
	reaped = KAOS_DOMAIN_DEAD,
};

inline constexpr std::uint8_t kReapQueued = 1 << 0, kReapRunning = 1 << 1, kReapAgain = 1 << 2;

// An arena slot: made by zeroing it, never by a constructor.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct alignas(64) DomainSlot {
	kaos::object::ObjectHeader header;
	kaos::object::CapTable table;
	crucible::sv::Space space;
	std::uint32_t space_lock; // rank 10: mappings and page tables (LLD-02.4)
	Life life;
	std::uint8_t reserved0[3];
	std::int64_t exit_code;
	std::uint32_t parent, first_child, next_sibling, prev_sibling; // arena indices, 0: none
	std::uint32_t threads;      // the first of its threads that have not exited, by koid, 0: none
	std::uint32_t live_threads; // how many
	std::uint32_t objects_used, objects_reserve, objects_limit; // §4.13; 0: no limit
	std::uint32_t quanta_held;
	std::uint32_t charged; // objects whose owner is this domain, not yet freed
	std::uint32_t authorities;
	std::uint64_t frames_used, frames_reserve, frames_limit; // LLD-02.4 §4.3
	std::uint32_t watch_head;                                // LLD-02.9
	std::uint8_t watch_count;
	std::uint8_t reserved1[3];
	std::uint32_t stop_count; // under the life lock, read anywhere (debug/stops.hpp)
	std::uint32_t map_dir; // LLD-02.4 §3.6, under space_lock: the records' directory frame, 0: none
	std::uint64_t map_hint;  // where the search for a gap begins (LLD-02.4 §4.15)
	std::uint32_t map_root;  // the tree by address
	std::uint32_t map_free;  // records given back
	std::uint32_t map_next;  // the first never used; 0: none has been
	std::uint32_t map_count; // in the tree
	// The reap (sched/reap.hpp), under the life lock but for the link, its queue's.
	std::uint32_t reap_next;
	std::uint32_t reap_thread; // the next of its threads to kill
	std::uint32_t reap_child;  // the next of its children
	std::uint32_t reap_slot;   // the next table slot to close, the reap's alone
	std::uint8_t reap_flags;
	std::uint8_t fault_kind; // what its threads' faults go to (ipc/fault.hpp), under the life lock
	std::uint8_t reserved2[2];
	std::uint32_t fault_index;
	std::uint64_t fault_gen; // 0: nothing
	std::uint32_t threads_tail;
	std::uint8_t reserved3[92];
};
static_assert(sizeof(DomainSlot) == 512 && offsetof(DomainSlot, table) == 64 &&
              offsetof(DomainSlot, space) == 192 && offsetof(DomainSlot, space_lock) == 256 &&
              offsetof(DomainSlot, map_hint) == 360 && offsetof(DomainSlot, reap_flags) == 400);

inline DomainSlot& domain_of(kaos::object::ObjectHeader& o)
{
	return reinterpret_cast<DomainSlot&>(o);
}
// `life` changes under the life lock; whoever reads it without has what it was.
inline void set_life(DomainSlot& d, Life l)
{
	__atomic_store_n(reinterpret_cast<std::uint8_t*>(&d.life), std::uint8_t(l), __ATOMIC_RELEASE);
}
inline Life life_of(const DomainSlot& d)
{
	return Life(__atomic_load_n(reinterpret_cast<const std::uint8_t*>(&d.life), __ATOMIC_ACQUIRE));
}

} // namespace kaos::core::object
