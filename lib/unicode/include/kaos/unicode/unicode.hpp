// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// UTF-8, Normalization Form C and default case folding (LLD-06.3 §3.8), by the tables of one
// version of Unicode. KFS compares names and makes index keys with these, and a volume names the
// version it was made with. No allocation: text goes from a span into a span.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace kaos::unicode {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;

struct Class {
	char32_t first, last;
	u8 ccc;
};
struct Map {
	char32_t cp;
	u16 offset, count;
};
struct Pair {
	char32_t first, second, composite;
};
struct Tables {
	u32 version; // 0x00MMmmuu
	std::span<const Class> classes;
	std::span<const Map> decomp_index;
	std::span<const char32_t> decomp_data;
	std::span<const Pair> pairs;
	std::span<const char32_t> back; // may combine with what stands before them
	std::span<const Map> fold_index;
	std::span<const char32_t> fold_data;
};

// The tables of a version, or nullptr: such a volume is mounted for reading only.
const Tables* tables(u32 version);
const Tables& latest();

// Shortest form, no surrogates, nothing above U+10FFFF.
bool utf8_valid(std::span<const u8> text);

// One code point from the front of valid UTF-8; `used` is its length. Empty text gives 0, 0.
char32_t utf8_next(std::span<const u8> text, std::size_t& used);
std::size_t utf8_put(char32_t cp, u8 out[4]);

struct Result {
	std::size_t size; // bytes written, always whole code points
	bool whole;       // false: `out` was full before the text ended
};
// NFC of valid UTF-8; with `fold` each code point is case-folded first (C and F). A combining
// sequence of more than kRun code points is normalised in pieces of that length.
Result nfc(const Tables& t, std::span<const u8> text, std::span<u8> out, bool fold);
inline constexpr std::size_t kRun = 64;

// The folding of one code point: 1 to 3 code points into `out`.
std::size_t fold(const Tables& t, char32_t cp, char32_t out[3]);

} // namespace kaos::unicode
