// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The Memory object's record (LLD-02.4 §3.3) and a domain's mapping records (§3.6).
#pragma once

#include "../hw/slots.hpp"
#include "../object/domain.hpp"
#include "../sched/slots.hpp"

#include <kaos/abi/calls.h>
#include <kaos/memory/page_index.hpp>

namespace kaos::core::vm {

namespace obj = kaos::object;
namespace sv = crucible::sv;
using kaos::mem::Pfn;
using object::DomainSlot;
using sched::Idx;
using sched::RbLink;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

struct ObjRef { // one incarnation of an object
	uint32_t index;
	uint8_t kind;
	uint8_t reserved[3];
	uint64_t gen;
};
static_assert(sizeof(ObjRef) == 16);

enum class Backing : uint8_t { Zero, Eager, Exec, Paged, Contiguous, Device, Slice };
inline constexpr uint8_t kMemSealed = 1 << 0, kMemResizable = 1 << 1; // mflags
// Sealed, but a SEAL has not yet filled the entries of every mapping made before.
inline constexpr uint8_t kMemUnfilled = 1 << 2;
inline constexpr uint8_t kMemWithinReach = 1 << 3; // `within` is a stream's

// The step operation in progress on an object (§4.10): what its next step does.
enum class Op : uint32_t {
	None,
	SealBack,    // a page in every hole
	SealFill,    // every mapping's entries
	ShrinkMaps,  // the entries of the pages to go
	ShrinkDrop,  // those pages
	ScanMaps,    // SCAN with CLEAR: the entries of the pages whose marks it took (§4.19)
	DiscardDrop, // DISCARD: the pages
	DiscardMaps, // their entries
};

// The object lock (header.lock, rank 40) covers the body.
struct alignas(64) MemorySlot {
	obj::ObjectHeader header;
	Pfn root;
	uint8_t height;
	Backing backing;
	uint8_t attr;
	uint8_t mflags;
	uint64_t size; // pages now
	uint64_t max;
	ObjRef pager; // Paged's
	ObjRef other; // a Slice's parent
	uint64_t other_first;
	uint64_t maps_head; // MapId of the first mapping, 0: none
	uint32_t maps_count;
	Op op;
	uint64_t op_cursor; // a walk of the mappings: the MapId of the next, 0: past the last
	uint64_t shrink_to;
	uint64_t resident;   // pages in the index
	uint32_t loaned;     // pages of its attachments to streams (§4.16)
	uint32_t contig_pfn; // Contiguous's run: its next frame that is not in the index yet
	uint8_t contig_order;
	uint8_t reserved0[7];
	uint64_t op_page;     // the next page: of the operation, or within the mapping at op_cursor
	mem::Within within;   // where its frames may be
	uint32_t contig_left; // of the run, from contig_pfn on
	uint8_t reserved[40];
};
static_assert(sizeof(MemorySlot) == 256 && offsetof(MemorySlot, root) == 64 &&
              offsetof(MemorySlot, size) == 72 && offsetof(MemorySlot, pager) == 88 &&
              offsetof(MemorySlot, other_first) == 120 && offsetof(MemorySlot, maps_head) == 128 &&
              offsetof(MemorySlot, op) == 140 && offsetof(MemorySlot, shrink_to) == 152 &&
              offsetof(MemorySlot, resident) == 160 && offsetof(MemorySlot, contig_order) == 176 &&
              offsetof(MemorySlot, op_page) == 184 && offsetof(MemorySlot, within) == 192);
static_assert(alignof(MemorySlot) == 64);

inline MemorySlot& memory_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<MemorySlot&>(o);
}

// ---- §3.6 --------------------------------------------------------------------------------------
// A record's name anywhere: the domain's arena index, then its number in the domain's table.
constexpr uint64_t map_id(uint32_t domain, Idx n)
{
	return uint64_t{domain} << 32 | n;
}

inline constexpr uint8_t kMapListed = 1 << 0; // MapRecord::flags: on its target's list
// Of Paged memory: an entry is writable only while its page's kSoftD is set (§4.19).
inline constexpr uint8_t kMapTracked = 1 << 1;

struct MapRecord {
	uint64_t va;
	uint64_t pages;
	ObjRef target;
	uint64_t first; // first page in the target
	uint8_t prot;   // sv::Prot
	uint8_t maxprot;
	uint8_t attr; // sv::Attr
	uint8_t flags;
	RbLink link; // by address; a free record: `left` is the next free one
	uint8_t reserved0[8];
	uint64_t obj_next, obj_prev; // MapIds on the target's list, under the target's lock
	uint64_t fill_cursor;
	uint64_t reserved1[5];

	uint64_t end() const { return va + pages * mem::kPageSize; }
};
static_assert(sizeof(MapRecord) == 128 && offsetof(MapRecord, first) == 32 &&
              offsetof(MapRecord, link) == 44 && offsetof(MapRecord, obj_next) == 64);

inline constexpr uint32_t kLeafRecords = mem::kPageSize / sizeof(MapRecord);
inline constexpr uint32_t kMapsPerDomain = mem::kFanout * kLeafRecords;

} // namespace kaos::core::vm
