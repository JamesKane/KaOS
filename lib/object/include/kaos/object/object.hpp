// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Objects' shared layout (LLD-02.3 §2, §3.1, §3.2, §3.8): kinds, the numbers, the state word,
// the 64-byte object header every arena slot starts with, statuses and the step cursor. The
// ABI's numbers (kinds, rights, statuses) come from kaos/abi; this header only names them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>

namespace kaos::object {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// ---- §2.1 ------------------------------------------------------------------------------------
enum class Kind : u8 {
	none = KAOS_KIND_NONE,
	domain = KAOS_KIND_DOMAIN,
	thread = KAOS_KIND_THREAD,
	sched_context = KAOS_KIND_SCHED_CONTEXT,
	memory = KAOS_KIND_MEMORY,
	endpoint = KAOS_KIND_ENDPOINT,
	signal = KAOS_KIND_SIGNAL,
	wait_set = KAOS_KIND_WAIT_SET,
	doorbell = KAOS_KIND_DOORBELL,
	window = KAOS_KIND_WINDOW,
	line = KAOS_KIND_LINE,
	stream = KAOS_KIND_STREAM,
	trap = KAOS_KIND_TRAP,
	lease = KAOS_KIND_LEASE,
	supply = KAOS_KIND_SUPPLY,
	part = KAOS_KIND_PART,
	reply_token = KAOS_KIND_REPLY_TOKEN,
	badge = KAOS_KIND_BADGE,
	stop = KAOS_KIND_STOP,
	registration = 32, // internal (LLD-02.9)
	supply_link = 33,  // internal (LLD-02.6, P2)
};
static_assert(KAOS_KIND_SUBMIT_RING == 15, "reserved: never an arena");

// ---- §2.2 ------------------------------------------------------------------------------------
inline constexpr unsigned kPinBits = 16;
inline constexpr unsigned kGenBits = 47;
inline constexpr u64 kGenMax = (u64{1} << kGenBits) - 1;
inline constexpr u32 kP = 16; // pins of one object in one step
constexpr u64 pin_headroom(u32 cores)
{
	return 2 * u64{cores} + 1;
}
inline constexpr u64 kRefMax = 0xFFFF'FFFF;
inline constexpr unsigned kSlotGenBits = 40;
inline constexpr u64 kSlotGenMax = (u64{1} << kSlotGenBits) - 1;
inline constexpr unsigned kHandleSlotBits = 24; // in the ABI; KaOS uses the low 16
inline constexpr u32 kTableSlots = 65'536;
inline constexpr u32 kTableSlotBytes = 32;
inline constexpr u32 kLeafSlots = 128;
inline constexpr u32 kDirEntries = 512;
inline constexpr u32 kHeaderBytes = 64;
inline constexpr u32 kStepUnits = 64; // K: a boot constant (§4.11)
inline constexpr u32 kReuseDelay = 64;
inline constexpr u32 kKoidBlock = 256;
inline constexpr u32 kQuantum = 16;
static_assert(kDirEntries * kLeafSlots == kTableSlots);

// ---- §2.3 ------------------------------------------------------------------------------------
inline constexpr u32 kRightGrant = KAOS_RIGHT_GRANT;
inline constexpr u32 kRightDestroy = KAOS_RIGHT_DESTROY;
inline constexpr u32 kRightInspect = KAOS_RIGHT_INSPECT;
inline constexpr u32 kRightManage = KAOS_RIGHT_MANAGE;

// ---- §2.4 ------------------------------------------------------------------------------------
enum class Status : u32 {
	ok = KAOS_OK,
	bad_handle = KAOS_BAD_HANDLE,
	revoked = KAOS_REVOKED,
	no_rights = KAOS_NO_RIGHTS,
	invalid = KAOS_INVALID,
	no_memory = KAOS_NO_MEMORY,
	busy = KAOS_BUSY,
	limit = KAOS_LIMIT,
};

// ---- §3.1 ------------------------------------------------------------------------------------
inline constexpr u64 kPinMask = (u64{1} << kPinBits) - 1;
inline constexpr u64 kDead = u64{1} << kPinBits;
inline constexpr u64 kGenOne = u64{1} << (kPinBits + 1);
constexpr u64 generation(u64 state)
{
	return state >> (kPinBits + 1);
}
static_assert(kGenBits + 1 + kPinBits == 64);
// A slot never used: generation 1, dead, no pins. Its first create makes generation 1 live.
inline constexpr u64 kFreshState = kGenOne | kDead;

// ---- §3.2 ------------------------------------------------------------------------------------
inline constexpr u8 kFlagTorn = 1, kFlagOnReclaim = 2, kFlagRetired = 4;

struct alignas(64) ObjectHeader {
	u64 state;      // §3.1
	u64 claim;      // highest generation whose part 2 was taken
	u64 kill_claim; // highest generation whose part 1 was taken
	u64 koid;       // 0 while free
	u32 refs;
	u32 lock;
	u32 owner;  // the charged Domain's arena index; 0: the kernel
	u32 meta;   // kind (bits 0-7), flags (8-15), max_pins (16-31): one world word
	u64 link;   // free list, or reclaim queue (next | prev << 32)
	u64 cursor; // teardown progress
};
static_assert(sizeof(ObjectHeader) == kHeaderBytes && alignof(ObjectHeader) == 64);
static_assert(offsetof(ObjectHeader, state) == 0 && offsetof(ObjectHeader, claim) == 8 &&
              offsetof(ObjectHeader, kill_claim) == 16 && offsetof(ObjectHeader, koid) == 24 &&
              offsetof(ObjectHeader, refs) == 32 && offsetof(ObjectHeader, lock) == 36 &&
              offsetof(ObjectHeader, owner) == 40 && offsetof(ObjectHeader, meta) == 44 &&
              offsetof(ObjectHeader, link) == 48 && offsetof(ObjectHeader, cursor) == 56);

// §3.2's kind, flags and max_pins share the 32-bit word at offset 44, read and written whole
// through the world (the world has no byte accesses). Little-endian, so the bytes are where §3.2
// puts them. Flags are written only by the party that holds a death's part 2 claim.
constexpr u32 make_meta(u8 kind, u8 flags)
{
	return u32{kind} | u32{flags} << 8;
}
constexpr u8 meta_kind(u32 m)
{
	return u8(m);
}
constexpr u8 meta_flags(u32 m)
{
	return u8(m >> 8);
}
// While ON_RECLAIM: whose queue. Nobody can pin a torn object, so max_pins is not written any more.
constexpr u8 meta_reclaim_core(u32 m)
{
	return u8(m >> 16);
}

// An entry of a reclaim queue: kind << 24 | index, 0: none. An arena has a 1 GiB window of slots of
// 64 bytes or more (profile.hpp), so an index has 24 bits; slot 0 is never given out.
constexpr u32 reclaim_code(u8 kind, u32 index)
{
	return u32{kind} << 24 | index;
}

// ---- §3.8 ------------------------------------------------------------------------------------
struct Cursor {
	u64 kind : 8;
	u64 index : 32;
	u64 reserved : 24;
	u64 generation : 47;
	u64 phase : 17;
};
static_assert(sizeof(Cursor) == 16);
struct LongCursor {
	Cursor obj;
	u64 position;
};

} // namespace kaos::object
