// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The wide printf family, which LLVM libc has not. The format is read here, and texts and
// characters are written here, for their widths count wide characters. A number is snprintf's: its
// text is ASCII.
#include "root.hpp"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

using namespace kaos::root;

namespace {

constexpr int kArguments = 128; // of the form %n$

enum class Kind : uint8_t { None, Int, Long, Max, Double, LongDouble, Pointer };

union Argument {
	intmax_t number;
	double d;
	long double ld;
	void* pointer;
};

struct Number { // a width or a precision
	bool given = false;
	int value = 0;    // if `from` is none
	int argument = 0; // *n$; -1: *
};

struct Spec {
	int argument = 0; // %n$; 0: the next
	bool left = false, zero = false;
	char flags[8] = {}; // as they were written
	Number width, precision;
	char length[6] = {}; // the longest is wf16
	int bits = 0;        // of w8 to wf64
	wchar_t conversion = 0;

	bool is_long() const
	{
		return bits == 64 || length[0] == 'l' || length[0] == 'j' || length[0] == 'z' ||
		       length[0] == 't';
	}
	Kind kind() const
	{
		switch (conversion) {
		case L'd':
		case L'i':
		case L'o':
		case L'u':
		case L'x':
		case L'X':
		case L'b':
		case L'B':
			return length[0] == 'j' ? Kind::Max : is_long() ? Kind::Long : Kind::Int;
		case L'c':
		case L'C':
			return Kind::Int;
		case L'a':
		case L'A':
		case L'e':
		case L'E':
		case L'f':
		case L'F':
		case L'g':
		case L'G':
			return length[0] == 'L' ? Kind::LongDouble : Kind::Double;
		case L's':
		case L'S':
		case L'p':
		case L'n':
			return Kind::Pointer;
		default:
			return Kind::None;
		}
	}
};

int read_int(const wchar_t*& p)
{
	int v = 0;
	for (; *p >= L'0' && *p <= L'9'; p++) {
		if (__builtin_mul_overflow(v, 10, &v) || __builtin_add_overflow(v, int(*p - L'0'), &v)) {
			v = INT_MAX;
		}
	}
	return v;
}

// n$ after a % or a *: n, or 0 and `p` as it was.
int read_position(const wchar_t*& p)
{
	const wchar_t* q = p;
	const int n = read_int(q);
	if (n == 0 || *q != L'$') {
		return 0;
	}
	p = q + 1;
	return n;
}

Number read_number(const wchar_t*& p)
{
	Number n;
	if (*p == L'*') {
		p++;
		n.given = true;
		n.argument = read_position(p);
		n.argument = n.argument != 0 ? n.argument : -1;
	} else if (*p >= L'0' && *p <= L'9') {
		n.given = true;
		n.value = read_int(p);
	}
	return n;
}

// `p` is after the %.
// C23's w8 to w64, and wf8 to wf64, whose types are as wide here. Any other number is no length.
void read_bits(Spec& s, const wchar_t*& p)
{
	const wchar_t* q = p + (p[1] == L'f' ? 2 : 1);
	const int bits = read_int(q);
	if (bits != 8 && bits != 16 && bits != 32 && bits != 64) {
		return;
	}
	s.bits = bits;
	for (size_t i = 0; p != q; i++) {
		s.length[i] = static_cast<char>(*p++);
	}
}

Spec read_spec(const wchar_t*& p)
{
	Spec s;
	s.argument = read_position(p);
	size_t flags = 0;
	for (; *p != 0 && wcschr(L"-+ #0'", *p) != nullptr; p++) {
		s.left = s.left || *p == L'-';
		s.zero = s.zero || *p == L'0';
		if (strchr(s.flags, static_cast<char>(*p)) == nullptr) {
			s.flags[flags++] = static_cast<char>(*p);
		}
	}
	s.width = read_number(p);
	if (*p == L'.') {
		p++;
		s.precision = read_number(p);
		s.precision.given = true;
	}
	if (*p == L'w') {
		read_bits(s, p);
	}
	for (size_t i = 0; s.bits == 0 && i < 2 && *p != 0 && wcschr(L"hljztL", *p) != nullptr; i++) {
		s.length[i] = static_cast<char>(*p++);
	}
	s.conversion = *p;
	p += *p != 0;
	return s;
}

Argument read_argument(va_list* list, Kind kind)
{
	Argument a{};
	switch (kind) {
	case Kind::None:
		break;
	case Kind::Int:
		a.number = va_arg(*list, int);
		break;
	case Kind::Long:
		a.number = va_arg(*list, long);
		break;
	case Kind::Max:
		a.number = va_arg(*list, intmax_t);
		break;
	case Kind::Double:
		a.d = va_arg(*list, double);
		break;
	case Kind::LongDouble:
		a.ld = va_arg(*list, long double);
		break;
	case Kind::Pointer:
		a.pointer = va_arg(*list, void*);
		break;
	}
	return a;
}

class Arguments
{
  public:
	explicit Arguments(va_list* list) : list_(list) {}

	// Before any is used. False: a format that has both forms, or leaves one out.
	bool prepare(const wchar_t* format)
	{
		Kind kinds[kArguments + 1] = {};
		int last = 0;
		bool plain = false;
		const auto see = [&](int position, Kind kind) {
			if (position <= 0) {
				plain = plain || position < 0 || kind != Kind::None;
			} else if (position <= kArguments) {
				kinds[position] = kind;
				last = position > last ? position : last;
			} else {
				last = kArguments + 1;
			}
		};
		for (const wchar_t* p = format; *p != 0;) {
			if (*p++ != L'%') {
				continue;
			}
			const Spec s = read_spec(p);
			if (s.conversion == L'%') {
				continue;
			}
			if (s.width.argument != 0) {
				see(s.width.argument, Kind::Int);
			}
			if (s.precision.argument != 0) {
				see(s.precision.argument, Kind::Int);
			}
			see(s.argument, s.kind());
		}
		if (last == 0) {
			return true;
		}
		if (plain || last > kArguments) {
			return false;
		}
		for (int i = 1; i <= last; i++) {
			if (kinds[i] == Kind::None) {
				return false;
			}
			values_[i] = read_argument(list_, kinds[i]);
		}
		return true;
	}
	Argument get(int position, Kind kind)
	{
		return position > 0 ? values_[position] : read_argument(list_, kind);
	}

  private:
	va_list* list_;
	Argument values_[kArguments + 1] = {};
};

class Out
{
  public:
	Out(wchar_t* to, size_t room) : to_(to), room_(room) {}
	explicit Out(FILE* file) : file_(file) {}

	void put(wchar_t c)
	{
		if (file_ != nullptr) {
			bad_ = bad_ || fputwc(c, file_) == WEOF;
		} else if (count_ + 1 < room_) {
			to_[count_] = c;
		}
		count_++;
	}
	void pad(int n, wchar_t with = L' ')
	{
		for (; n > 0; n--) {
			put(with);
		}
	}
	// What the function answers.
	int finish(bool ok)
	{
		if (file_ == nullptr && room_ != 0) {
			to_[count_ < room_ ? count_ : room_ - 1] = 0;
			ok = ok && count_ < room_; // unlike snprintf: too little room is an error
		}
		if (count_ > INT_MAX) {
			return fail(EOVERFLOW);
		}
		return ok && !bad_ ? static_cast<int>(count_) : -1;
	}
	size_t count() const { return count_; }

  private:
	FILE* file_ = nullptr;
	wchar_t* to_ = nullptr;
	size_t room_ = 0;
	size_t count_ = 0;
	bool bad_ = false;
};

// The next character of a multibyte or a wide text, 0 at its end. False: not a character.
bool next(const char*& narrow, const wchar_t*& wide, mbstate_t& state, wchar_t& c)
{
	if (narrow == nullptr) {
		c = *wide++;
		return true;
	}
	const size_t n = mbrtowc(&c, narrow, MB_LEN_MAX, &state);
	if (n > MB_LEN_MAX) {
		return false;
	}
	narrow += n;
	return true;
}

bool put_text(Out& out, const Spec& s, const void* text, bool wide_text, int width, int precision)
{
	const char* narrow = wide_text || text == nullptr ? nullptr : static_cast<const char*>(text);
	const wchar_t* wide = text == nullptr ? L"(null)" : static_cast<const wchar_t*>(text);
	int length = 0;
	const char* n = narrow;
	const wchar_t* w = wide;
	mbstate_t state{};
	for (wchar_t c = 0; precision < 0 || length < precision; length++) {
		if (!next(n, w, state, c)) {
			return false;
		}
		if (c == 0) {
			break;
		}
	}
	out.pad(s.left ? 0 : width - length);
	state = {};
	for (int i = 0; i < length; i++) {
		wchar_t c = 0;
		(void)next(narrow, wide, state, c);
		out.put(c);
	}
	out.pad(s.left ? width - length : 0);
	return true;
}

bool put_char(Out& out, const Spec& s, const Argument& a, int width)
{
	wint_t c = static_cast<wint_t>(a.number);
	if (s.conversion == L'c' && s.length[0] != 'l') {
		c = btowc(static_cast<unsigned char>(a.number));
		if (c == WEOF) {
			errno = EILSEQ;
			return false;
		}
	}
	out.pad(s.left ? 0 : width - 1);
	out.put(static_cast<wchar_t>(c));
	out.pad(s.left ? width - 1 : 0);
	return true;
}

int print_number(char* to, size_t room, const char* format, const Spec& s, const Argument& a,
                 int width, int precision)
{
	switch (s.kind()) {
	case Kind::Int:
		return snprintf(to, room, format, width, precision, static_cast<int>(a.number));
	case Kind::Long:
		return snprintf(to, room, format, width, precision, static_cast<long>(a.number));
	case Kind::Max:
		return snprintf(to, room, format, width, precision, a.number);
	case Kind::Double:
		return snprintf(to, room, format, width, precision, a.d);
	case Kind::LongDouble:
		return snprintf(to, room, format, width, precision, a.ld);
	default:
		return snprintf(to, room, format, width, precision, a.pointer);
	}
}

bool put_number(Out& out, const Spec& s, const Argument& a, int width, int precision)
{
	char format[24] = "%";
	(void)strlcat(format, s.flags, sizeof format);
	(void)strlcat(format, "*.*", sizeof format);
	(void)strlcat(format, s.length, sizeof format);
	const char conversion[2] = {static_cast<char>(s.conversion), 0};
	(void)strlcat(format, conversion, sizeof format);
	char small[128];
	char* text = small;
	const int n = print_number(small, sizeof small, format, s, a, width, precision);
	if (n >= static_cast<int>(sizeof small)) {
		text = static_cast<char*>(malloc(static_cast<size_t>(n) + 1));
		if (text == nullptr) {
			return false;
		}
		(void)print_number(text, static_cast<size_t>(n) + 1, format, s, a, width, precision);
	}
	for (int i = 0; i < n; i++) {
		out.put(static_cast<unsigned char>(text[i]));
	}
	if (text != small) {
		free(text);
	}
	return n >= 0;
}

void store_count(const Spec& s, void* to, size_t count)
{
	if (s.bits == 8 || (s.length[0] == 'h' && s.length[1] == 'h')) {
		*static_cast<signed char*>(to) = static_cast<signed char>(count);
	} else if (s.bits == 16 || s.length[0] == 'h') {
		*static_cast<short*>(to) = static_cast<short>(count);
	} else if (s.is_long()) {
		*static_cast<long*>(to) = static_cast<long>(count);
	} else {
		*static_cast<int*>(to) = static_cast<int>(count);
	}
}

bool print(Out& out, const wchar_t* format, va_list* list)
{
	Arguments arguments(list);
	if (!arguments.prepare(format)) {
		errno = EINVAL;
		return false;
	}
	for (const wchar_t* p = format; *p != 0;) {
		if (*p != L'%') {
			out.put(*p++);
			continue;
		}
		p++;
		Spec s = read_spec(p);
		if (s.conversion == L'%') {
			out.put(L'%');
			continue;
		}
		int width = s.width.value, precision = s.precision.given ? s.precision.value : -1;
		if (s.width.argument != 0) {
			width = static_cast<int>(arguments.get(s.width.argument, Kind::Int).number);
			if (width < 0) {
				width = width == INT_MIN ? INT_MAX : -width;
				if (!s.left) {
					s.left = true;
					(void)strlcat(s.flags, "-", sizeof s.flags);
				}
			}
		}
		if (s.precision.argument != 0) {
			precision = static_cast<int>(arguments.get(s.precision.argument, Kind::Int).number);
		}
		const Kind kind = s.kind();
		if (kind == Kind::None) {
			errno = EINVAL;
			return false;
		}
		const Argument a = arguments.get(s.argument, kind);
		bool ok = true;
		switch (s.conversion) {
		case L's':
			ok = put_text(out, s, a.pointer, s.length[0] == 'l', width, precision);
			break;
		case L'S':
			ok = put_text(out, s, a.pointer, true, width, precision);
			break;
		case L'c':
		case L'C':
			ok = put_char(out, s, a, width);
			break;
		case L'n':
			store_count(s, a.pointer, out.count());
			break;
		default:
			ok = put_number(out, s, a, width, precision);
			break;
		}
		if (!ok) {
			return false;
		}
	}
	return true;
}

int print(Out out, const wchar_t* format, va_list arguments)
{
	va_list copy;
	va_copy(copy, arguments);
	const bool ok = print(out, format, &copy);
	va_end(copy);
	return out.finish(ok);
}

} // namespace

extern "C" {

int vfwprintf(FILE* __restrict f, const wchar_t* __restrict format, va_list arguments) noexcept
{
	return print(Out(f), format, arguments);
}

int vwprintf(const wchar_t* __restrict format, va_list arguments) noexcept
{
	return print(Out(stdout), format, arguments);
}

int vswprintf(wchar_t* __restrict to, size_t room, const wchar_t* __restrict format,
              va_list arguments) noexcept
{
	return print(Out(to, room), format, arguments);
}

int fwprintf(FILE* __restrict f, const wchar_t* __restrict format, ...) noexcept
{
	va_list arguments;
	va_start(arguments, format);
	const int n = vfwprintf(f, format, arguments);
	va_end(arguments);
	return n;
}

int wprintf(const wchar_t* __restrict format, ...) noexcept
{
	va_list arguments;
	va_start(arguments, format);
	const int n = vwprintf(format, arguments);
	va_end(arguments);
	return n;
}

int swprintf(wchar_t* __restrict to, size_t room, const wchar_t* __restrict format, ...) noexcept
{
	va_list arguments;
	va_start(arguments, format);
	const int n = vswprintf(to, room, format, arguments);
	va_end(arguments);
	return n;
}

} // extern "C"
