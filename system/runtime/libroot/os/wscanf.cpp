// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The wide scanf family, which LLVM libc has not. A number's characters are gathered here, by its
// grammar and one at a time, and then strtoumax or strtold reads them.
#include "root.hpp"

#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

using namespace kaos::root;

namespace {

class In
{
  public:
	explicit In(const wchar_t* text) : text_(text) {}
	explicit In(FILE* file) : file_(file) {}

	wint_t peek()
	{
		if (!have_) {
			next_ = file_ != nullptr ? fgetwc(file_)
			        : *text_ != 0    ? static_cast<wint_t>(*text_)
			                         : WEOF;
			have_ = true;
		}
		return next_;
	}
	void take()
	{
		have_ = false;
		count_++;
		if (file_ == nullptr) {
			text_++;
		}
	}
	// The character that was looked at and not taken goes back.
	void finish()
	{
		if (file_ != nullptr && have_ && next_ != WEOF) {
			(void)ungetwc(next_, file_);
		}
	}
	size_t count() const { return count_; }

  private:
	const wchar_t* text_ = nullptr;
	FILE* file_ = nullptr;
	wint_t next_ = WEOF;
	bool have_ = false;
	size_t count_ = 0;
};

struct Spec {
	bool store = true;
	bool allocate = false;
	size_t width = 0; // 0: none given
	char length[3] = {};
	wchar_t conversion = 0;
	const wchar_t *set = nullptr, *set_end = nullptr; // %[
	bool negated = false;

	bool wide() const { return length[0] == 'l' || conversion == L'S' || conversion == L'C'; }
	// %[a-z]
	bool in_set(wchar_t c) const
	{
		bool in = false;
		for (const wchar_t* p = set; p < set_end; p++) {
			if (p + 2 < set_end && p[1] == L'-') {
				in = in || (c >= p[0] && c <= p[2]);
				p += 2;
			} else {
				in = in || c == *p;
			}
		}
		return in != negated;
	}
};

// `p` is after the %. False: no format.
bool read_spec(const wchar_t*& p, Spec& s)
{
	if (*p == L'*') {
		s.store = false;
		p++;
	}
	for (; *p >= L'0' && *p <= L'9'; p++) {
		s.width = s.width * 10 + static_cast<size_t>(*p - L'0');
	}
	if (*p == L'm') {
		s.allocate = true;
		p++;
	}
	for (size_t i = 0; i < 2 && *p != 0 && wcschr(L"hljztL", *p) != nullptr; i++) {
		s.length[i] = static_cast<char>(*p++);
	}
	s.conversion = *p;
	if (*p == 0) {
		return false;
	}
	p++;
	if (s.conversion == L'[') {
		s.negated = *p == L'^';
		p += s.negated;
		s.set = p;
		// A ] that comes first is one of the set.
		s.set_end = *p != 0 ? wcschr(p + 1, L']') : nullptr;
		if (s.set_end == nullptr) {
			return false;
		}
		p = s.set_end + 1;
	}
	return true;
}

// Characters to the program's buffer, or to one made for it.
class Text
{
  public:
	Text(const Spec& s, va_list* list) : wide_(s.wide()), store_(s.store), allocate_(s.allocate)
	{
		if (store_ && allocate_) {
			result_ = va_arg(*list, void**);
		} else if (store_) {
			at_ = va_arg(*list, char*);
		}
	}
	bool put(wchar_t c)
	{
		if (!store_) {
			return true;
		}
		char bytes[MB_LEN_MAX];
		size_t n = sizeof c;
		if (wide_) {
			memcpy(bytes, &c, sizeof c);
		} else {
			mbstate_t state{};
			n = wcrtomb(bytes, c, &state);
			if (n > sizeof bytes) {
				return false;
			}
		}
		if (allocate_ && size_ + n + sizeof c > room_) {
			const size_t more = room_ * 2 + 64;
			auto* const grown = static_cast<char*>(realloc(at_, more));
			if (grown == nullptr) {
				return false;
			}
			at_ = grown;
			room_ = more;
		}
		memcpy(at_ + size_, bytes, n);
		size_ += n;
		return true;
	}
	// With a NUL unless it is %c's. `ok` false: nothing was read.
	bool finish(bool ok, bool end)
	{
		ok = ok && (!end || put_end());
		if (!ok && allocate_) {
			free(at_);
			at_ = nullptr;
		}
		if (result_ != nullptr && ok) {
			*result_ = at_;
		}
		return ok;
	}

  private:
	bool put_end()
	{
		const bool wide = wide_;
		const bool ok = wide ? put(L'\0') : true;
		if (!wide && store_) {
			if (allocate_ && at_ == nullptr) {
				return false;
			}
			at_[size_] = 0;
		}
		return ok;
	}

	bool wide_, store_, allocate_;
	void** result_ = nullptr;
	char* at_ = nullptr;
	size_t size_ = 0, room_ = 0;
};

// A number's characters. Past the room they are counted and dropped, which only a number with
// more than a thousand digits can see.
class Digits
{
  public:
	Digits(In& in, size_t width) : in_(in), left_(width != 0 ? width : SIZE_MAX) {}
	// Takes the next character if it is one of `these`.
	bool take(const char* these)
	{
		if (left_ == 0) {
			return false;
		}
		const wint_t c = in_.peek();
		if (c == 0 || c > 127 || strchr(these, static_cast<int>(c)) == nullptr) {
			return false;
		}
		in_.take();
		left_--;
		if (size_ + 1 < sizeof text_) {
			text_[size_++] = static_cast<char>(c);
		}
		return true;
	}
	bool take_all(const char* these)
	{
		bool any = false;
		while (take(these)) {
			any = true;
		}
		return any;
	}
	// A word, in capitals or not. Half of it is a failure, for there is no way back.
	bool word(const char* lower)
	{
		for (; *lower != 0; lower++) {
			const char both[3] = {*lower, static_cast<char>(*lower - 'a' + 'A'), 0};
			if (!take(both)) {
				return false;
			}
		}
		return true;
	}
	bool more_is(const char* these)
	{
		const wint_t c = left_ != 0 ? in_.peek() : WEOF;
		return c != 0 && c < 128 && strchr(these, static_cast<int>(c)) != nullptr;
	}
	const char* text() const { return text_; }

  private:
	In& in_;
	size_t left_;
	size_t size_ = 0;
	char text_[1024] = {};
};

constexpr char kDecimal[] = "0123456789", kHex[] = "0123456789abcdefABCDEF";

bool read_integer(Digits& d, int base)
{
	(void)d.take("+-");
	bool any = false;
	if ((base == 0 || base == 16 || base == 2) && d.take("0")) {
		any = true;
		if (base != 2 && d.take("xX")) {
			return d.take_all(kHex);
		}
		if (base != 16 && d.take("bB")) {
			return d.take_all("01");
		}
		base = base == 0 ? 8 : base;
	}
	const char* const digits = base == 16  ? kHex
	                           : base == 8 ? "01234567"
	                           : base == 2 ? "01"
	                                       : kDecimal;
	return d.take_all(digits) || any;
}

bool read_real(Digits& d)
{
	(void)d.take("+-");
	if (d.more_is("iI")) {
		return d.word("inf") && (!d.more_is("iI") || d.word("inity"));
	}
	if (d.more_is("nN")) {
		if (!d.word("nan")) {
			return false;
		}
		if (d.take("(")) {
			(void)d.take_all("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_");
			return d.take(")");
		}
		return true;
	}
	bool any = d.take("0");
	const bool hex = any && d.take("xX");
	const char* const digits = hex ? kHex : kDecimal;
	any = (d.take_all(digits)) || (any && !hex);
	if (d.take(".")) {
		any = d.take_all(digits) || any;
	}
	if (any && d.take(hex ? "pP" : "eE")) {
		(void)d.take("+-");
		return d.take_all(kDecimal);
	}
	return any;
}

void store_integer(const Spec& s, void* to, uintmax_t v)
{
	if (s.conversion == L'p') {
		*static_cast<void**>(to) = reinterpret_cast<void*>(v);
	} else if (s.length[0] == 'h' && s.length[1] == 'h') {
		*static_cast<unsigned char*>(to) = static_cast<unsigned char>(v);
	} else if (s.length[0] == 'h') {
		*static_cast<unsigned short*>(to) = static_cast<unsigned short>(v);
	} else if (s.length[0] == 0) {
		*static_cast<unsigned*>(to) = static_cast<unsigned>(v);
	} else {
		*static_cast<unsigned long*>(to) = v;
	}
}

void store_real(const Spec& s, void* to, const char* text)
{
	if (s.length[0] == 'L') {
		*static_cast<long double*>(to) = strtold(text, nullptr);
	} else if (s.length[0] == 'l') {
		*static_cast<double*>(to) = strtod(text, nullptr);
	} else {
		*static_cast<float*>(to) = strtof(text, nullptr);
	}
}

int base_of(wchar_t conversion)
{
	switch (conversion) {
	case L'i':
		return 0;
	case L'o':
		return 8;
	case L'x':
	case L'X':
	case L'p':
		return 16;
	case L'b':
		return 2;
	default:
		return 10;
	}
}

// One conversion after its white space. False: the input does not match.
bool convert(In& in, const Spec& s, va_list* list)
{
	switch (s.conversion) {
	case L'c':
	case L'C':
	case L's':
	case L'S':
	case L'[': {
		const bool chars = s.conversion == L'c' || s.conversion == L'C';
		const size_t width = s.width != 0 ? s.width : chars ? 1 : SIZE_MAX;
		Text text(s, list);
		size_t n = 0;
		bool ok = true;
		for (; ok && n < width; n++) {
			const wint_t c = in.peek();
			if (c == WEOF || (s.conversion == L'[' && !s.in_set(static_cast<wchar_t>(c))) ||
			    (!chars && s.conversion != L'[' && iswspace(c) != 0)) {
				break;
			}
			ok = text.put(static_cast<wchar_t>(c));
			in.take();
		}
		return text.finish(ok && n != 0 && (!chars || n == width), !chars);
	}
	case L'a':
	case L'A':
	case L'e':
	case L'E':
	case L'f':
	case L'F':
	case L'g':
	case L'G': {
		Digits d(in, s.width);
		if (!read_real(d)) {
			return false;
		}
		if (s.store) {
			store_real(s, va_arg(*list, void*), d.text());
		}
		return true;
	}
	default: {
		Digits d(in, s.width);
		const int base = base_of(s.conversion);
		if (!read_integer(d, base)) {
			return false;
		}
		if (s.store) {
			const bool is_signed = s.conversion == L'd' || s.conversion == L'i';
			const uintmax_t v = is_signed
			                        ? static_cast<uintmax_t>(strtoimax(d.text(), nullptr, base))
			                        : strtoumax(d.text(), nullptr, base);
			store_integer(s, va_arg(*list, void*), v);
		}
		return true;
	}
	}
}

void skip_space(In& in)
{
	while (in.peek() != WEOF && iswspace(in.peek()) != 0) {
		in.take();
	}
}

int scan(In& in, const wchar_t* format, va_list* list)
{
	int stored = 0;
	bool any = false; // a conversion was made: then the end of the input is no EOF
	const auto end = [&] { return any || in.peek() != WEOF ? stored : EOF; };
	for (const wchar_t* p = format; *p != 0;) {
		if (iswspace(static_cast<wint_t>(*p)) != 0) {
			skip_space(in);
			p++;
			continue;
		}
		if (*p != L'%' || p[1] == L'%') {
			if (*p == L'%') {
				skip_space(in);
				p++;
			}
			if (in.peek() != static_cast<wint_t>(*p)) {
				return end();
			}
			in.take();
			p++;
			continue;
		}
		p++;
		Spec s;
		if (!read_spec(p, s)) {
			return end();
		}
		if (s.conversion == L'n') {
			if (s.store) {
				store_integer(s, va_arg(*list, void*), in.count());
			}
			continue;
		}
		if (s.conversion != L'c' && s.conversion != L'C' && s.conversion != L'[') {
			skip_space(in);
		}
		if (in.peek() == WEOF || !convert(in, s, list)) {
			return end();
		}
		any = true;
		stored += s.store;
	}
	return stored;
}

int scan(In in, const wchar_t* format, va_list arguments)
{
	va_list copy;
	va_copy(copy, arguments);
	const int n = scan(in, format, &copy);
	va_end(copy);
	in.finish();
	return n;
}

} // namespace

extern "C" {

int vfwscanf(FILE* __restrict f, const wchar_t* __restrict format, va_list arguments) noexcept
{
	return scan(In(f), format, arguments);
}

int vwscanf(const wchar_t* __restrict format, va_list arguments) noexcept
{
	return scan(In(stdin), format, arguments);
}

int vswscanf(const wchar_t* __restrict text, const wchar_t* __restrict format,
             va_list arguments) noexcept
{
	return scan(In(text), format, arguments);
}

int fwscanf(FILE* __restrict f, const wchar_t* __restrict format, ...) noexcept
{
	va_list arguments;
	va_start(arguments, format);
	const int n = vfwscanf(f, format, arguments);
	va_end(arguments);
	return n;
}

int wscanf(const wchar_t* __restrict format, ...) noexcept
{
	va_list arguments;
	va_start(arguments, format);
	const int n = vwscanf(format, arguments);
	va_end(arguments);
	return n;
}

int swscanf(const wchar_t* __restrict text, const wchar_t* __restrict format, ...) noexcept
{
	va_list arguments;
	va_start(arguments, format);
	const int n = vswscanf(text, format, arguments);
	va_end(arguments);
	return n;
}

} // extern "C"
