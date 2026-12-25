// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Sniffer rules, as the BeBook has them: what a file's first bytes say about its type.
//
//     0.8 [0:64] (-i "<html" | "<!doctype html")      one of them, from byte 0 to 64
//     1.0 ("RIFF") ([8] "WAVE" | [8] 'AVI ')          each group has to match
//     0.5 (0xffd8 & 0xfff0)                           with a mask
//
// Any program may write a rule, so what one can cost is bounded when it is read.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::sniff {

inline constexpr size_t kReach = 4096;     // of a file, from its start: more is never looked at
inline constexpr size_t kTextMax = 4096;   // of a rule
inline constexpr size_t kPatternsMax = 64; // in a rule
inline constexpr size_t kWork = 1 << 20;   // comparisons of bytes that a rule may need

struct Pattern {
	std::string bytes, mask;   // no mask, or as long as the bytes
	uint32_t from = 0, to = 0; // where it may begin, both ends
	bool fold = false;         // -i: the case of ASCII letters does not count
};
struct Rule {
	double priority = 0;                      // 0 to 1
	std::vector<std::vector<Pattern>> groups; // one of each group
};
struct Error {
	size_t place = 0; // in the text
	const char* text = nullptr;
};

// False: `out` is empty.
bool parse(std::string_view text, Rule& out, Error& error);
bool matches(const Rule& rule, std::span<const std::byte> start);

// Without a rule that matches: is it text? UTF-8 whose control characters are those of text. The
// last character may be cut.
bool is_text(std::span<const std::byte> start);

} // namespace kaos::sniff
