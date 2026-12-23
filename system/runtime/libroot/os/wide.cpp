// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The rest of <wchar.h>, <wctype.h> and <uchar.h> that LLVM libc has not. A wchar_t is a code
// point.
#include "root.hpp"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <uchar.h>
#include <wchar.h>
#include <wctype.h>

namespace {

struct Range {
	uint32_t first, last;
};
#include "width_table.inc"

template <size_t N> bool in(const Range (&table)[N], uint32_t c)
{
	size_t low = 0, high = N;
	while (low < high) {
		const size_t at = (low + high) / 2;
		if (table[at].last < c) {
			low = at + 1;
		} else {
			high = at;
		}
	}
	return low < N && table[low].first <= c;
}

// An mbstate_t of <uchar.h>'s functions: LLVM libc's `total bytes` is 4 at most, so these say that
// the state is one of ours. `value` and `count` are then as each function wants them.
constexpr uint8_t kHighSurrogate = 0xff, kPendingUnits = 0xfe, kPartialUtf8 = 0xfd;

constexpr auto kTooFew = static_cast<size_t>(-2), kPending = static_cast<size_t>(-3);

size_t bad()
{
	errno = EILSEQ;
	return static_cast<size_t>(-1);
}

bool surrogate(uint32_t c)
{
	return c >= 0xd800 && c < 0xe000;
}

} // namespace

extern "C" {

int wcwidth(wchar_t c) noexcept
{
	const auto v = static_cast<uint32_t>(c);
	if (v < 0x20 || (v >= 0x7f && v < 0xa0)) {
		return v == 0 ? 0 : -1;
	}
	if (v > 0x10ffff || surrogate(v)) {
		return -1;
	}
	return v < 0xa0 ? 1 : in(kNoColumn, v) ? 0 : in(kTwoColumns, v) ? 2 : 1;
}

int wcswidth(const wchar_t* text, size_t size) noexcept
{
	int total = 0;
	for (; size != 0 && *text != 0; text++, size--) {
		const int w = wcwidth(*text);
		if (w < 0) {
			return -1;
		}
		total += w;
	}
	return total;
}

int wcsncasecmp(const wchar_t* a, const wchar_t* b, size_t size) noexcept
{
	for (; size != 0; a++, b++, size--) {
		const wint_t x = towlower(static_cast<wint_t>(*a)), y = towlower(static_cast<wint_t>(*b));
		if (x != y) {
			return x < y ? -1 : 1;
		}
		if (x == 0) {
			return 0;
		}
	}
	return 0;
}

int wcscasecmp(const wchar_t* a, const wchar_t* b) noexcept
{
	return wcsncasecmp(a, b, SIZE_MAX);
}

size_t wcsftime(wchar_t* __restrict to, size_t room, const wchar_t* __restrict format,
                const struct tm* __restrict time) noexcept
{
	const size_t size = wcslen(format) * MB_LEN_MAX + 1;
	auto* const narrow = static_cast<char*>(malloc(size));
	char* text = nullptr;
	size_t n = 0;
	if (narrow != nullptr && wcstombs(narrow, format, size) != static_cast<size_t>(-1) &&
	    !__builtin_mul_overflow(room, size_t{MB_LEN_MAX}, &n)) {
		text = static_cast<char*>(malloc(n + 1));
		n = text != nullptr ? strftime(text, n + 1, narrow, time) : 0;
		if (n != 0) {
			n = mbstowcs(to, text, room);
			n = n < room ? n : 0; // too long, or no text: the same answer
		}
	}
	free(text);
	free(narrow);
	return n;
}

int iswctype_l(wint_t c, wctype_t type, locale_t) noexcept
{
	return iswctype(c, type);
}

wctrans_t wctrans(const char* name) noexcept
{
	return strcmp(name, "tolower") == 0 ? 1 : strcmp(name, "toupper") == 0 ? 2 : 0;
}

wint_t towctrans(wint_t c, wctrans_t how) noexcept
{
	return how == 1 ? towlower(c) : how == 2 ? towupper(c) : c;
}

// ---- <uchar.h> ----------------------------------------------------------------------------------

size_t mbrtoc32(char32_t* __restrict out, const char* __restrict text, size_t size,
                mbstate_t* __restrict state) noexcept
{
	static mbstate_t own;
	wchar_t c = 0;
	const size_t n = mbrtowc(&c, text, size, state != nullptr ? state : &own);
	if (out != nullptr && text != nullptr && n < kPending) {
		*out = static_cast<char32_t>(c);
	}
	return n;
}

size_t c32rtomb(char* __restrict out, char32_t c, mbstate_t* __restrict state) noexcept
{
	static mbstate_t own;
	return wcrtomb(out, static_cast<wchar_t>(c), state != nullptr ? state : &own);
}

size_t mbrtoc16(char16_t* __restrict out, const char* __restrict text, size_t size,
                mbstate_t* __restrict state) noexcept
{
	static mbstate_t own;
	mbstate_t& s = state != nullptr ? *state : own;
	if (text == nullptr) {
		s = {};
		return 0;
	}
	if (s.__field3 == kHighSurrogate) { // the second half of the last answer
		if (out != nullptr) {
			*out = static_cast<char16_t>(s.__field1);
		}
		s = {};
		return kPending;
	}
	wchar_t wide = 0;
	const size_t n = mbrtowc(&wide, text, size, &s);
	if (n >= kPending) {
		return n;
	}
	auto c = static_cast<uint32_t>(wide);
	if (c >= 0x10000) {
		c -= 0x10000;
		s = {.__field1 = 0xdc00 | (c & 0x3ff), .__field2 = 0, .__field3 = kHighSurrogate};
		c = 0xd800 | c >> 10;
	}
	if (out != nullptr) {
		*out = static_cast<char16_t>(c);
	}
	return n;
}

size_t c16rtomb(char* __restrict out, char16_t c, mbstate_t* __restrict state) noexcept
{
	static mbstate_t own;
	mbstate_t& s = state != nullptr ? *state : own;
	if (out == nullptr) {
		s = {};
		return 1;
	}
	uint32_t v = c;
	if (s.__field3 == kHighSurrogate) {
		if (v < 0xdc00 || v >= 0xe000) {
			return bad();
		}
		v = 0x10000 + ((s.__field1 & 0x3ff) << 10) + (v & 0x3ff);
		s = {};
	} else if (v >= 0xd800 && v < 0xdc00) {
		s = {.__field1 = v, .__field2 = 0, .__field3 = kHighSurrogate};
		return 0;
	}
	return wcrtomb(out, static_cast<wchar_t>(v), &s); // refuses a second half alone
}

size_t mbrtoc8(char8_t* __restrict out, const char* __restrict text, size_t size,
               mbstate_t* __restrict state) noexcept
{
	static mbstate_t own;
	mbstate_t& s = state != nullptr ? *state : own;
	if (text == nullptr) {
		s = {};
		return 0;
	}
	if (s.__field3 == kPendingUnits) {
		if (out != nullptr) {
			*out = static_cast<char8_t>(s.__field1 & 0xff);
		}
		s.__field1 >>= 8;
		if (--s.__field2 == 0) {
			s = {};
		}
		return kPending;
	}
	wchar_t wide = 0;
	const size_t n = mbrtowc(&wide, text, size, &s);
	if (n >= kPending) {
		return n;
	}
	char units[MB_LEN_MAX] = {};
	mbstate_t fresh{};
	const size_t count = wcrtomb(units, wide, &fresh);
	if (out != nullptr) {
		*out = static_cast<char8_t>(units[0]);
	}
	if (count > 1) {
		s = {.__field1 = 0, .__field2 = static_cast<uint8_t>(count - 1), .__field3 = kPendingUnits};
		for (size_t i = count - 1; i > 0; i--) {
			s.__field1 = s.__field1 << 8 | static_cast<uint8_t>(units[i]);
		}
	}
	return n;
}

// `out` gets a character at its last unit, for the units before may yet turn out wrong.
size_t c8rtomb(char* __restrict out, char8_t c, mbstate_t* __restrict state) noexcept
{
	static mbstate_t own;
	mbstate_t& s = state != nullptr ? *state : own;
	if (out == nullptr) {
		s = {};
		return 1;
	}
	if (s.__field3 != kPartialUtf8) {
		s = {.__field1 = 0, .__field2 = 0, .__field3 = kPartialUtf8};
	}
	s.__field1 |= uint32_t{c} << (8 * s.__field2++);
	char units[4];
	__builtin_memcpy(units, &s.__field1, sizeof units);
	mbstate_t fresh{};
	wchar_t wide = 0;
	const size_t n = mbrtowc(&wide, units, s.__field2, &fresh);
	if (n == kTooFew) {
		return 0;
	}
	const size_t count = s.__field2;
	s = {};
	if (n > count) {
		return bad();
	}
	__builtin_memcpy(out, units, count);
	return count;
}

} // extern "C"
