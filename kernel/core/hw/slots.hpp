// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The hardware objects' records (LLD-02.6 §3.4): leases, and the windows, lines and
// streams made from them.
#pragma once

#include "../sched/slots.hpp"

#include <kaos/abi/hw.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/object/object.hpp>

namespace kaos::core::hw {

namespace obj = kaos::object;
using sched::Idx;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

enum class LeaseState : uint8_t { Minted, Held, Quiescing, Severing, Clear };

// §2.6, LeaseSlot::flags.
inline constexpr uint8_t kLeaseRoot = 1 << 0, kLeaseDone = 1 << 2, kLeaseGone = 1 << 3,
                         kLeaseForced = 1 << 4, kLeaseConsole = 1 << 6;
// §2.6, LineObject::st.
inline constexpr uint8_t kLineDelivered = 1 << 0, kLineBound = 1 << 4, kLineDying = 1 << 5;

inline constexpr uint64_t kWindowPagesMax = uint64_t{1} << 18;

// First in the body of every kind that is made from a lease. An object holds one reference on its
// lease; `next` and `prev` are obj::reclaim_codes, under the lease's lock.
struct DerivedLink {
	Idx lease;
	uint32_t next, prev;
	uint8_t linked;  // on the lease's list
	uint8_t counted; // in the lease's `derived`: until its teardown is over
	uint8_t reserved[2];
	uint64_t lease_gen;
};
static_assert(sizeof(DerivedLink) == 24);

struct alignas(64) LeaseSlot {
	obj::ObjectHeader header;
	Idx parent, first_child, next_sibling, prev_sibling; // P2
	uint32_t derived_head;                               // a reclaim_code: those not yet killed
	uint32_t derived;                                    // those whose teardown is not over
	uint32_t side;                                       // holders of MANAGE
	Idx watch_head;
	uint8_t watch_count;
	uint8_t state; // a LeaseState, atomic: written under the lock
	uint8_t flags;
	uint8_t nsupplies; // P2, with msi_used, children, supply_koid, part and spec
	uint16_t children;
	uint16_t msi_used;
	uint64_t deadline_ns;
	sched::KTimer timer; // class Lease
	uint64_t supply_koid[4];
	Idx part;
	Idx streams; // one a device
	kaos_lease_spec spec;
	uint32_t nstreams;
	uint8_t reserved[412];
};
static_assert(sizeof(LeaseSlot) == 1024 && offsetof(LeaseSlot, state) == 97 &&
              offsetof(LeaseSlot, timer) == 112);

struct alignas(64) WindowSlot {
	obj::ObjectHeader header;
	DerivedLink link;
	uint64_t phys;
	uint64_t pages;
	uint8_t attr; // sv::Attr
	uint8_t reserved0[3];
	uint32_t maps;      // records on maps_head
	uint64_t maps_head; // a MapId (LLD-02.4 §3.6)
	uint64_t reserved1;
};
static_assert(sizeof(WindowSlot) == 128 && offsetof(WindowSlot, maps_head) == 112);

struct alignas(64) LineObject {
	obj::ObjectHeader header;
	DerivedLink link;
	uint32_t source;
	uint16_t core; // where it is routed
	uint8_t st;
	uint8_t reserved0;
	uint64_t count;   // deliveries
	uint64_t last_ns; // the last one's time
	Idx watch_head;
	uint8_t watch_count;
	uint8_t reserved1[3];
	uint32_t moderate_ns; // P2
	uint32_t reserved2;
};
static_assert(sizeof(LineObject) == 128 && offsetof(LineObject, count) == 96);

// §3.1: the physical addresses a device gets at, and what it calls them.
struct Reach {
	uint32_t nwin;
	uint32_t reserved;
	kaos_reach_win win[2];
};
inline constexpr uint16_t kStreamDirect = 1 << 0, kStreamNoncoherent = 1 << 1; // §3.4, flags
inline constexpr uint32_t kDirectMax = 256;                                    // a lease's streams

// The stream's lock covers the table and the counts.
struct alignas(64) StreamSlot {
	obj::ObjectHeader header;
	DerivedLink link;
	uint64_t device_id;
	uint64_t decide; // P2 (§4.8)
	uint64_t table;  // the frame of its AttachTable, 0: nothing was ever attached
	Reach reach;
	Idx next_stream; // of the lease's, under its lock
	uint16_t attaches;
	uint16_t flags;
	uint64_t pages_loaned;
	uint8_t reserved[72];
};
static_assert(sizeof(StreamSlot) == 256 && offsetof(StreamSlot, decide) == 96 &&
              offsetof(StreamSlot, reach) == 112);

struct alignas(64) TrapSlot {
	obj::ObjectHeader header;
	DerivedLink link;
	uint32_t mask; // the functions it may call, 1 << KAOS_TRAP_FN_*
	uint32_t reserved0;
	uint64_t reserved[4];
};
static_assert(sizeof(TrapSlot) == 128);

inline LeaseSlot& lease_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<LeaseSlot&>(o);
}
inline WindowSlot& window_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<WindowSlot&>(o);
}
inline LineObject& line_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<LineObject&>(o);
}
inline StreamSlot& stream_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<StreamSlot&>(o);
}
inline TrapSlot& trap_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<TrapSlot&>(o);
}
inline DerivedLink& link_of(obj::ObjectHeader& o)
{
	return window_of(o).link; // at the same place in every derived kind
}
static_assert(offsetof(WindowSlot, link) == offsetof(LineObject, link) &&
              offsetof(WindowSlot, link) == offsetof(StreamSlot, link) &&
              offsetof(WindowSlot, link) == offsetof(TrapSlot, link));

} // namespace kaos::core::hw
