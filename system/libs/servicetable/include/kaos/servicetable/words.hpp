// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The words of a line, as the service table has them, and the driver manifests too (LLD-05.3).
#pragma once

#include <cstdint>
#include <kstd/str_view.hpp>

namespace kaos::words {

using kstd::StrView;

inline bool blank(char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

// The next word of `rest`, which loses it; empty at the end.
inline StrView next_word(StrView& rest)
{
	size_t from = 0;
	while (from < rest.size() && blank(rest[from])) {
		from++;
	}
	size_t to = from;
	while (to < rest.size() && !blank(rest[to])) {
		to++;
	}
	const StrView word = rest.substr(from, to - from);
	rest = rest.substr(to);
	return word;
}

// Without the comment, if one begins at a word's start, and the blanks at both ends.
inline StrView trimmed(StrView line)
{
	size_t end = line.size();
	for (size_t i = 0; i < line.size(); i++) {
		if (line[i] == '#' && (i == 0 || blank(line[i - 1]))) {
			end = i;
			break;
		}
	}
	size_t from = 0;
	while (from < end && blank(line[from])) {
		from++;
	}
	while (end > from && blank(line[end - 1])) {
		end--;
	}
	return line.substr(from, end - from);
}

inline bool number(StrView s, uint64_t most, uint64_t& out)
{
	uint64_t v = 0;
	if (s.empty()) {
		return false;
	}
	for (const char c : s) {
		if (c < '0' || c > '9' || v > (most - uint64_t(c - '0')) / 10) {
			return false;
		}
		v = v * 10 + uint64_t(c - '0');
	}
	out = v;
	return true;
}

} // namespace kaos::words
