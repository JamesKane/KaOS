// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a terminal's provider and the programs on it share (LLD-10.4 §3.5, §4.8): the page that says
// how the terminal is, the messages that change it, and the order of a descriptor's handles.
#pragma once

#include <cstddef>
#include <cstdint>

namespace kaos::pty {

// <termios.h>'s numbers, which are FreeBSD's. libroot checks that they are the same.
enum : std::uint32_t {
	kInlcr = 0x40,
	kIgncr = 0x80,
	kIcrnl = 0x100,
	kIxon = 0x200,
	kIutf8 = 0x4000, // of c_iflag

	kOpost = 0x1,
	kOnlcr = 0x2, // of c_oflag

	kEchoke = 0x1,
	kEchoe = 0x2,
	kEchok = 0x4,
	kEcho = 0x8,
	kEchonl = 0x10,
	kEchoctl = 0x40,
	kIsig = 0x80,
	kIcanon = 0x100,
	kIexten = 0x400,
	kTostop = 0x40'0000,
	kNoflsh = 0x8000'0000, // of c_lflag
};
enum Char : std::uint8_t {
	kEof = 0,
	kEol = 1,
	kEol2 = 2,
	kErase = 3,
	kWerase = 4,
	kKill = 5,
	kReprint = 6,
	kIntr = 8,
	kQuit = 9,
	kSusp = 10,
	kStart = 12,
	kStop = 13,
	kLnext = 14,
	kMin = 16,
	kTime = 17,
	kChars = 20,
};
inline constexpr std::uint8_t kNoChar = 0xFF; // _POSIX_VDISABLE

struct Attributes { // struct termios
	std::uint32_t iflag = kIcrnl | kIxon | kIutf8;
	std::uint32_t oflag = kOpost | kOnlcr;
	std::uint32_t cflag = 0xB00; // CS8 | CREAD
	std::uint32_t lflag = kIcanon | kIsig | kIexten | kEcho | kEchoe | kEchoke | kEchoctl;
	std::uint8_t chars[kChars] = {4, // ^D
	                              kNoChar, kNoChar, 0x7F,
	                              0x17, // ^W
	                              0x15, // ^U
	                              0x12, // ^R
	                              kNoChar,
	                              3,    // ^C
	                              0x1C, // ^\ .
	                              0x1A, // ^Z
	                              kNoChar,
	                              0x11, // ^Q
	                              0x13, // ^S
	                              0x16, // ^V
	                              kNoChar, 1,       0,    kNoChar, kNoChar};
	std::uint32_t reserved = 0;
	std::uint32_t input_speed = 38400, output_speed = 38400;
	bool operator==(const Attributes&) const = default;
};
static_assert(sizeof(Attributes) == 48 && offsetof(Attributes, chars) == 16);

struct Size {
	std::uint16_t rows = 24, columns = 80, x_pixels = 0, y_pixels = 0;
	bool operator==(const Size&) const = default;
};
struct State {
	Attributes attributes;
	Size size;
	std::int64_t foreground = 0; // the group that the keyboard's signals are for; 0: none
	std::uint64_t reserved = 0;
};
struct Page {
	std::uint64_t seq = 0; // odd while the provider writes (LLD-02.1 §4.9)
	State state;
};
static_assert(sizeof(Page) == 80 && offsetof(Page, state.size) == 56 &&
              offsetof(Page, state.foreground) == 64);

// The page's one writer, and its readers.
inline void write_page(Page& page, const State& state)
{
	auto* const to = reinterpret_cast<std::uint64_t*>(&page.state);
	std::uint64_t words[sizeof(State) / 8];
	__builtin_memcpy(words, &state, sizeof state);
	const std::uint64_t seq = __atomic_load_n(&page.seq, __ATOMIC_RELAXED);
	__atomic_store_n(&page.seq, seq + 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	for (std::size_t i = 0; i < sizeof(State) / 8; i++) {
		__atomic_store_n(&to[i], words[i], __ATOMIC_RELAXED);
	}
	__atomic_store_n(&page.seq, seq + 2, __ATOMIC_RELEASE);
}
// False: the provider was in the middle of it each time, or died there. What is read then is
// some mixture.
inline bool read_page(const Page& page, State& state)
{
	const auto* const from = reinterpret_cast<const std::uint64_t*>(&page.state);
	std::uint64_t words[sizeof(State) / 8];
	bool whole = false;
	for (int tries = 0; tries < 10'000 && !whole; tries++) {
		const std::uint64_t seq = __atomic_load_n(&page.seq, __ATOMIC_ACQUIRE);
		for (std::size_t i = 0; i < sizeof(State) / 8; i++) {
			words[i] = __atomic_load_n(&from[i], __ATOMIC_RELAXED);
		}
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		whole = seq % 2 == 0 && __atomic_load_n(&page.seq, __ATOMIC_RELAXED) == seq;
	}
	__builtin_memcpy(&state, words, sizeof state);
	return whole;
}

// A descriptor's handles: the input pipe's read end, the output pipe's write end, the page, and
// the badge that the messages go to.
inline constexpr std::uint32_t kInputAt = 0, kOutputAt = 4, kPageAt = 8, kControlAt = 9,
                               kHandles = 10;
// A program that is given this slot becomes the controller; what the slot holds is not used.
inline constexpr char kControllerSlot[] = "terminal";

enum Tag : std::uint64_t {
	kSetAttributes = 1, // 7 words: Attributes, and Flush
	kSetSize = 2,       // 1: Size
	kSetController = 3, // a Signal with RAISE. The answer: a badge that may SET_FOREGROUND
	kSetForeground = 4, // 1: the group
};
enum Flush : std::uint64_t { kFlushInput = 1 }; // the line that is being typed too

} // namespace kaos::pty
