// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Text put together in memory that is given: no heap, and what does not fit is left out. Another
// team's bytes go through escaped() or quoted(), so that none of them can look like a line of the
// system's own (LLD-03.7 §3.2, §3.5).
#pragma once

#include <cstdint>
#include <kstd/str_view.hpp>

namespace kaos::service {

class Text
{
  public:
	Text(char* memory, size_t size) : at_(memory), most_(size) {}

	const char* data() const { return at_; }
	size_t size() const { return size_; }
	bool full() const { return size_ == most_; }
	size_t room() const { return most_ - size_; }
	kstd::StrView view() const { return {at_, size_}; }
	void cut(size_t size) { size_ = size < size_ ? size : size_; }
	// The last `keep` bytes stay free until this says otherwise.
	void reserve(size_t keep) { most_ -= keep; }
	void unreserve(size_t keep) { most_ += keep; }

	Text& put(char c)
	{
		if (size_ < most_) {
			at_[size_++] = c;
		}
		return *this;
	}
	Text& operator<<(kstd::StrView s)
	{
		for (const char c : s) {
			put(c);
		}
		return *this;
	}
	Text& operator<<(const char* s)
	{
		while (*s != 0) {
			put(*s++);
		}
		return *this;
	}
	Text& operator<<(uint64_t v) { return number(v, 1); }
	Text& operator<<(uint32_t v) { return number(v, 1); }
	Text& operator<<(int64_t v)
	{
		if (v < 0) {
			put('-');
			return number(~static_cast<uint64_t>(v) + 1, 1);
		}
		return number(static_cast<uint64_t>(v), 1);
	}
	Text& number(uint64_t v, uint32_t digits)
	{
		char d[20];
		uint32_t n = 0;
		do {
			d[n++] = static_cast<char>('0' + v % 10);
			v /= 10;
		} while (v != 0 || n < digits);
		while (n != 0) {
			put(d[--n]);
		}
		return *this;
	}
	Text& hex(uint64_t v, uint32_t digits = 16)
	{
		while (digits != 0) {
			put("0123456789abcdef"[v >> (4 * --digits) & 15]);
		}
		return *this;
	}
	// Control characters as \xNN; bytes of UTF-8 stay. In quotes `\` and `"` too, so that the
	// text can be had back.
	Text& escaped(kstd::StrView s, bool quotes = false)
	{
		for (const char c : s) {
			[[maybe_unused]] const auto b = static_cast<uint8_t>(c);
			if (kEscapes && (b < 0x20 || b == 0x7F || (quotes && (c == '\\' || c == '"')))) {
				*this << "\\x";
				hex(b, 2);
				continue;
			}
			put(c);
		}
		return *this;
	}
	Text& quoted(kstd::StrView s)
	{
		put('"');
		escaped(s, true);
		return put('"');
	}
	// `812.043117`: seconds with `digits` of their fraction, 9 at most.
	Text& seconds(uint64_t ns, uint32_t digits)
	{
		number(ns / 1'000'000'000, 1);
		uint64_t fraction = ns % 1'000'000'000;
		for (uint32_t i = digits; i < 9; i++) {
			fraction /= 10;
		}
		put('.');
		return number(fraction, digits);
	}

  private:
#ifdef KAOS_TEXT_FLAW_NOT_ESCAPED
	static constexpr bool kEscapes = false;
#else
	static constexpr bool kEscapes = true;
#endif
	char* at_;
	size_t most_, size_ = 0;
};

template <size_t N> class TextOf : public Text
{
  public:
	TextOf() : Text(memory_, N) {}
	TextOf(const TextOf&) = delete;
	TextOf& operator=(const TextOf&) = delete;

  private:
	char memory_[N]{};
};

} // namespace kaos::service
