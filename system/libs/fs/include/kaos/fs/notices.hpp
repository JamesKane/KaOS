// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A session's ring of notices, read (LLD-06.6 §3.2, §4.2): without libbe and without a system
// call, for the kit's thread, for libroot and for tests. The server may be hostile and write
// while this side reads: a notice is copied out once, and what was copied is checked.
#pragma once

#include <kaos/fs/protocol.h>
#include <kaos/ring/user_world.hpp>
#include <optional>
#include <string_view>

namespace kaos::fs {

struct Notice {
	kaos_fs_notice head{};
	char name[KAOS_FS_NAME_MAX + 1]{};
	std::string_view text() const { return {name, head.name_length}; }
};

// Bytes of the two regions for `slots` notice slots.
constexpr size_t notice_server_bytes(size_t slots)
{
	return ring::layout::slots + slots * sizeof(kaos_fs_notice);
}
inline constexpr size_t kNoticeClientBytes = 4096;

class NoticeReader
{
  public:
	enum Got : uint8_t { None, One, Broken };

	// `mine`: the client's page, which this formats; it is given to the server after.
	static bool format(std::byte* mine, size_t size)
	{
		return ring::Consumer<ring::UserWorld>::format(mine, size);
	}
	// `theirs`: the server's region, as it came with NOTICES' answer.
	bool attach(std::byte* mine, size_t mine_size, const std::byte* theirs, size_t theirs_size)
	{
		in_ = ring::Consumer<ring::UserWorld>::attach(mine, mine_size, theirs, theirs_size,
		                                              sizeof(kaos_fs_notice), KAOS_FS_RING_NOTICES);
		return in_.has_value();
	}
	void detach() { in_.reset(); }
	bool attached() const { return in_.has_value(); }

	// The next notice. Broken: the ring has nonsense in it, and is of no use any more; the
	// watches are to be made again, as after a server's restart (§4.2).
	Got next(Notice& out)
	{
		if (!in_ || in_->broken()) {
			return in_ ? Broken : None;
		}
		const uint64_t ready = in_->ready();
		if (ready == 0) {
			return in_->broken() ? Broken : None;
		}
		kaos_fs_notice slot{};
		in_->get(0, &slot);
		const uint32_t more = (uint32_t{slot.name_length} + 63) / 64;
		if (slot.slots != 1 + more || slot.slots > ready || !known(slot)) {
			in_.reset();
			return Broken;
		}
		out.head = slot;
		for (uint32_t i = 0; i < more; i++) {
			in_->get(1 + i, out.name + size_t{64} * i);
		}
		out.name[slot.name_length] = 0;
		for (uint32_t i = 0; i < slot.name_length; i++) {
			if (out.name[i] == 0) { // a name has no NUL in it
				in_.reset();
				return Broken;
			}
		}
		(void)in_->release(slot.slots);
		return One;
	}
	// About to sleep until a notice is there. False: one is there already.
	bool prepare_wait() { return in_ && in_->prepare_wait(1) == ring::Wait::sleep; }
	void end_wait()
	{
		if (in_) {
			in_->end_wait();
		}
	}

  private:
	static bool known(const kaos_fs_notice& n)
	{
		const bool opcode =
		    (n.opcode >= KAOS_FS_NOTE_CREATED && n.opcode <= KAOS_FS_NOTE_UNMOUNTED) ||
		    n.opcode == KAOS_FS_NOTE_OVERFLOW || n.opcode == KAOS_FS_NOTE_QUERY_END;
		return opcode && n.kind <= KAOS_FS_NOTE_VOLUMES;
	}
	std::optional<ring::Consumer<ring::UserWorld>> in_;
};

} // namespace kaos::fs
