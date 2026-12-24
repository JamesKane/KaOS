// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#pragma once

#include <cstring>
#include <kaos/fsserver/core.hpp>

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

} // namespace kaos::fsserver
