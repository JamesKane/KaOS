// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A session's ring of notices, written (LLD-06.6 §3.2, §4.1): for the core of a file system
// server and for the vfs's notices of volumes. Nothing here waits: a ring that is full loses
// notices, and its reader is told so once there is room again.
#pragma once

#include <kaos/fs/protocol.h>
#include <kaos/ring/user_world.hpp>
#include <optional>
#include <string_view>

namespace kaos::fsserver {

class NoticeRing
{
  public:
	// Bytes of the server's region for `slots` slots.
	static constexpr size_t bytes(size_t slots)
	{
		return ring::layout::slots + slots * sizeof(kaos_fs_notice);
	}
	// `mine`: the server's region, which this formats. `peer`: the client's page.
	bool open(std::byte* mine, size_t mine_size, const std::byte* peer, size_t peer_size,
	          size_t slots)
	{
		using Out = ring::Producer<ring::UserWorld>;
		out_.reset();
		overflow_ = false;
		if (!Out::format(mine, mine_size, sizeof(kaos_fs_notice), slots, KAOS_FS_RING_NOTICES)) {
			return false;
		}
		out_ = Out::attach(mine, mine_size, peer, peer_size, sizeof(kaos_fs_notice),
		                   KAOS_FS_RING_NOTICES);
		return out_.has_value();
	}
	void close() { out_.reset(); }
	bool is_open() const { return out_.has_value(); }
	bool overflowed() const { return overflow_; }

	// True: the reader's bell is to be rung. `volume` is told with an overflow.
	bool put(kaos_fs_notice n, std::string_view name, uint32_t volume)
	{
		if (!out_ || name.size() > KAOS_FS_NAME_MAX) {
			return false;
		}
		bool ring = resume(volume);
		ring::Producer<ring::UserWorld>& out = ring::there(out_);
		if (overflow_) {
#if defined(KAOS_NOTICE_FLAW_FLOOD_WAITS)
			for (volatile int i = 0; i < 400'000; i = i + 1) { // the control: it waits for room
			}
#endif
			return ring; // dropped
		}
		const uint32_t more = (uint32_t(name.size()) + 63) / 64;
		// One slot is always kept for the overflow's notice.
#if defined(KAOS_NOTICE_FLAW_NO_OVERFLOW)
		if (out.space() < 1 + more) {
			return ring; // the control: lost without a word
		}
#else
		if (out.space() < 2 + more) {
			overflow_ = true;
			return ring;
		}
#endif
		n.slots = uint8_t(1 + more);
		n.name_length = uint8_t(name.size());
		out.put(0, &n);
		for (uint32_t i = 0; i < more; i++) {
			char piece[64]{};
			const size_t at = size_t{64} * i;
			__builtin_memcpy(piece, name.data() + at,
			                 name.size() - at < 64 ? name.size() - at : 64);
			out.put(1 + i, piece);
		}
		ring = out.publish(n.slots) || ring;
		return ring;
	}
	// After an overflow, when half of the ring is free again (kResume): the overflow's notice,
	// and notices begin again. True: the reader's bell is to be rung.
	bool resume(uint32_t volume)
	{
		if (!out_ || !overflow_) {
			return false;
		}
		ring::Producer<ring::UserWorld>& out = ring::there(out_);
		if (out.space() < out.slot_count() / 2) {
			return false;
		}
		kaos_fs_notice n{};
		n.opcode = KAOS_FS_NOTE_OVERFLOW;
		n.slots = 1;
		n.volume = volume;
		out.put(0, &n);
		overflow_ = false;
		(void)out.publish(1);
		return true; // whatever the threshold says: this one must be seen
	}

  private:
	std::optional<ring::Producer<ring::UserWorld>> out_;
	bool overflow_ = false;
};

} // namespace kaos::fsserver
