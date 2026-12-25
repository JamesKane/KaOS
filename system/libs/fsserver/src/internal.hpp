// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#pragma once

#include <cstring>
#include <kaos/fsserver/core.hpp>
#include <kaos/fsserver/notices.hpp>
#include <map>
#include <tuple>

namespace kaos::fsserver {

// A refusal of the call itself: one of the reply tags 1 to 12, told apart from a status_t by
// its sign.
inline Step refuse(uint32_t tag)
{
	return {Step::Failed, int32_t(tag)};
}
inline uint32_t low(uint64_t word)
{
	return uint32_t(word);
}
inline uint32_t high(uint64_t word)
{
	return uint32_t(word >> 32);
}
inline std::string_view chars(std::span<const uint8_t> bytes)
{
	return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
template <class T> void append(std::vector<uint8_t>& to, const T& value)
{
	const auto* p = reinterpret_cast<const uint8_t*>(&value);
	to.insert(to.end(), p, p + sizeof value);
}
inline void append(std::vector<uint8_t>& to, std::string_view text)
{
	to.insert(to.end(), text.begin(), text.end());
}
inline bool is_dir(uint32_t mode)
{
	return (mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR;
}
inline bool is_link(uint32_t mode)
{
	return (mode & KAOS_MODE_TYPE) == KAOS_MODE_LINK;
}
// The rights that a new fid or export may have from one with `have`; false: it asks for more.
inline bool narrow(uint32_t have, uint32_t& asked)
{
	if ((asked & ~uint32_t{KAOS_FS_APPEND_ONLY} & ~have) != 0 ||
	    (asked & ~uint32_t{KAOS_FS_RIGHTS}) != 0) {
		return false;
	}
	asked |= have & KAOS_FS_APPEND_ONLY; // it only takes away
	return true;
}

inline constexpr uint16_t kMasterSession = 0xFFFF;
inline constexpr Ino kDead = ~Ino{0}; // a fid or export whose node was not there after a restart

// What the core keeps for notices (LLD-06.6): in memory alone.
// What live queries had of a node at the last commit, found out before its first change since then.
struct Core::Changed {
	struct Was {
		uint64_t query = 0;
		Ino directory = 0;
		std::string name;
	};
	std::vector<Was> was;
	std::vector<uint64_t> known; // the queries that `was` is about
	std::vector<uint64_t> loose; // of these, the ones whose first answer was not read to its end
};

struct Core::Notices {
	struct Watch {
		uint32_t session = 0, flags = 0;
		uint64_t cookie = 0;
	};
	struct Stat { // of one node for one watch
		uint64_t last = 0, due = 0;
		uint32_t fields = 0;
	};
	using StatKey = std::tuple<Ino, uint32_t, uint64_t>; // node, session, cookie
	std::vector<NoticeRing> rings = std::vector<NoticeRing>(KAOS_FS_SESSIONS);
	std::vector<uint32_t> counts = std::vector<uint32_t>(KAOS_FS_SESSIONS);
	std::unordered_multimap<Ino, Watch> watches;
	std::map<StatKey, Stat> stats;
	std::vector<uint32_t> bells; // sessions
	uint64_t now = 0;
	uint32_t live = 0; // queries
	// LLD-06.5 §4.7: what the open transaction has changed, and what the one before it had, whose
	// commit is under way or done.
	struct Later {
		uint64_t query = 0;
		kaos_fs_notice notice{};
		std::string name;
	};
	struct Transaction {
		std::unordered_map<Ino, Changed> nodes;
		std::vector<Later> after; // that a directory has moved or is gone: behind all the rest
		uint64_t lost = 0;        // queries up to this one ask again: too much has changed
	};
	Transaction open, closed;
	uint64_t open_txn = 0, closed_txn = 0;
	std::vector<Later> held; // of `closed`: known already, and to be sent when it is durable
	bool waits = false;      // for the disk
};

} // namespace kaos::fsserver
