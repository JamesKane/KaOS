// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What two teams' libbe say to each other (LLD-04.2 §2, §3): the calls on a team's endpoint, and
// the two regions of a connection. The other side may be hostile: nothing here is trusted before it
// is checked.
#pragma once

#include <SupportDefs.h>
#include <bit>
#include <cstddef>
#include <kaos/ring/ring.hpp>
#include <optional>
#include <vector>

namespace BPrivate {

// ---- Sizes and times ----------------------------------------------------------------------------

inline constexpr uint32 kEndpointLimit = 1024;
inline constexpr uint32 kSendSlots = 64, kReplySlots = 64;
inline constexpr uint32 kSendArena = 8 << 10, kReplyArena = 4 << 10;
inline constexpr uint32 kMinSlots = 16, kMaxSlots = 1024;
inline constexpr uint32 kMinArena = 4 << 10, kMaxArena = 1 << 20;
inline constexpr uint32 kHot = 8; // messages in one second
inline constexpr bigtime_t kSecond = 1'000'000;
inline constexpr bigtime_t kIdleTime = 30 * kSecond;
inline constexpr bigtime_t kReclaim = 2 * kSecond;
inline constexpr uint32 kConnectionsSoft = 1024, kConnectionsHard = 1536;
inline constexpr uint32 kPerCookie = 4;
inline constexpr uint32 kMaxRoutes = 1024;
inline constexpr uint32 kMaxAddresses = 64;
inline constexpr bigtime_t kCallTime = kSecond;
inline constexpr bigtime_t kPrompt = 20'000;
inline constexpr bigtime_t kSuspect = 10 * kSecond;
inline constexpr uint32 kTeamHandles = 16'384;
inline constexpr uint64 kQueuedBytes = uint64{16} << 20;
inline constexpr uint64 kHeldBytes = uint64{4} << 20;
inline constexpr uint64 kPageSize = 4096;

inline constexpr uint32 kCallWords = 32;
inline constexpr uint32 kCallCaps = 3;

// ---- Calls (§3.1) -------------------------------------------------------------------------------

inline constexpr uint64 kWireVersion = 1;

enum CallTag : uint64 {
	kProbe = 1,
	kSession = 2,
	kMessage = 16,
	kAsk = 17,
	kConnect = 18,
	kJoin = 19,
	kDeposit = 20,
	kFetch = 21,
	kPortWrite = 22,
};
enum ReplyTag : uint64 {
	kDone = 0,
	kBadRequest = 1,
	kNotAllowed = 2,
	kNotFound = 3,
	kNoMemory = 5,
	kLimit = 6,
	kOther = 8,
	kUnsupported = 9,
	kWouldBlock = 10,
	kAnswer = 32,
	kAnswerLarge = 33,
	kAnswerHeld = 34,
	kNoAnswer = 35,
};
inline constexpr uint32 kDepositDrop = 1 << 0;

// What a badge on a team's endpoint is for: bits 56 to 59 of its value (LLD-04.3 §3.3).
enum class BadgeKind : uint8 { messenger = 1, connection = 2, port = 3, held = 4 };
struct BadgeValue {
	static constexpr uint64 make(BadgeKind kind, uint32 index, uint32 generation)
	{
		return uint64(kind) << 56 | uint64{generation} << 24 | index;
	}
	static constexpr uint32 kMaxIndex = (1u << 24) - 1;
	explicit constexpr BadgeValue(uint64 value)
	    : index(uint32(value) & kMaxIndex), generation(uint32(value >> 24)),
	      kind(BadgeKind(value >> 56))
	{
	}
	uint32 index;
	uint32 generation;
	BadgeKind kind;
};

// ---- Slots (§3.3) -------------------------------------------------------------------------------

inline constexpr uint64 kSendFormat = 0x3153'424B;  // 'KBS1'
inline constexpr uint64 kReplyFormat = 0x3141'424B; // 'KBA1'

enum SendKind : uint16 { kSlotMessage = 1, kSlotEndRoute = 2, kSlotEndAddress = 3 };
enum ReplyKind : uint16 { kSlotAnswer = 1, kSlotNoAnswer = 2 };
inline constexpr uint16 kSlotLarge = 1 << 0;
inline constexpr uint16 kSlotHeld = 1 << 1;

struct SendSlot {
	uint16 kind;
	uint16 flags;
	uint32 value;
	uint32 offset;
	uint32 size;
	uint32 deposit;
	uint32 address;
	uint64 reserved;
};
struct ReplySlotWire {
	uint16 kind;
	uint16 flags;
	uint32 reply_id;
	uint32 offset;
	uint32 size;
	uint32 held;
	uint32 reserved0;
	uint64 reserved1;
};
inline constexpr size_t kSlotSize = 32;
static_assert(sizeof(SendSlot) == kSlotSize && sizeof(ReplySlotWire) == kSlotSize);

// ---- The regions (§3.2) -------------------------------------------------------------------------

enum ConnectionState : uint64 { kOpen = 0, kClosing = 1, kClosed = 2, kGone = 3 };

struct Shape {
	uint32 send_slots = kSendSlots;
	uint32 reply_slots = kReplySlots;
	uint32 send_arena = kSendArena;
	uint32 reply_arena = kReplyArena;

	constexpr bool valid() const
	{
		const auto within = [](uint32 n, uint32 low, uint32 high) {
			return std::has_single_bit(n) && n >= low && n <= high;
		};
		return within(send_slots, kMinSlots, kMaxSlots) &&
		       within(reply_slots, kMinSlots, kMaxSlots) &&
		       within(send_arena, kMinArena, kMaxArena) &&
		       within(reply_arena, kMinArena, kMaxArena);
	}
	// The largest message that goes by the arena.
	constexpr uint32 send_piece() const { return send_arena / 4; }
	constexpr uint32 reply_piece() const { return reply_arena / 2; }
};

// Where things are in a region whose producer part has so many slots.
struct Region {
	static constexpr size_t kConsumerPart = KAOS_RING_OFF_SLOTS;
	constexpr Region(uint32 slots, uint32 arena_bytes)
	    : producer(KAOS_RING_OFF_SLOTS + kSlotSize * slots),
	      consumer((producer + 127) & ~size_t{127}), state(consumer + kConsumerPart),
	      arena((consumer + kConsumerPart + 128 + kPageSize - 1) & ~(kPageSize - 1)),
	      bytes((arena + arena_bytes + kPageSize - 1) & ~(kPageSize - 1))
	{
	}
	size_t producer; // bytes of the producer part, which is at 0
	size_t consumer; // of the other ring
	size_t state;
	size_t arena;
	size_t bytes;
};
static_assert(Region(64, kSendArena).consumer == 2688 && Region(64, kSendArena).arena == 4096);
static_assert(Region(64, kSendArena).bytes == 3 * kPageSize);
static_assert(Region(64, kReplyArena).bytes == 2 * kPageSize);

// ---- The use of an arena ------------------------------------------------------------------------

// The producer's own note of what each slot has used. Space comes back in the order in which it
// was taken, when the consumer releases the slots: he can free too late, and nothing else (§4.5).
class Arena
{
  public:
	Arena(uint32 bytes, uint32 slots) : size_(bytes), end_(slots) {}

	// `published` slots in all, `out` of them not yet released.
	void released(uint64 published, uint64 out)
	{
		if (const uint64 back = published - out; back > back_) {
			back_ = back;
			begin_ = end_[(back - 1) & (end_.size() - 1)];
		}
	}
	// Where `bytes` in one piece can go, or none.
	std::optional<uint32> place(uint32 bytes) const
	{
		const uint64 at = start(bytes);
		return at + bytes - begin_ <= size_ ? std::optional(uint32(at % size_)) : std::nullopt;
	}
	// For the slot that is published next.
	void take(uint64 slot, uint32 bytes)
	{
		if (bytes != 0) {
			used_ = start(bytes) + bytes;
		}
		end_[slot & (end_.size() - 1)] = used_;
	}

  private:
	uint64 start(uint32 bytes) const
	{
		const uint64 left = size_ - used_ % size_;
		return bytes <= left ? used_ : used_ + left;
	}

	uint64 size_;
	std::vector<uint64> end_;
	uint64 begin_ = 0; // these two only grow
	uint64 used_ = 0;
	uint64 back_ = 0;
};

} // namespace BPrivate
