// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BString. All changes go through Splice(), which alone knows about memory.
#include <String.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace {

struct Head {
	int32 length;
	int32 room;
};
constexpr int64 kMost = INT32_MAX - int64(sizeof(Head)) - 1;

Head* head(char* text)
{
	return reinterpret_cast<Head*>(text) - 1;
}
std::string_view view(const char* text)
{
	return text == nullptr ? std::string_view() : std::string_view(text);
}
std::string_view view(const char* text, int32 most)
{
	return text == nullptr || most <= 0 ? std::string_view()
	                                    : std::string_view(text, strnlen(text, size_t(most)));
}
char low(char c)
{
	return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
}
bool blank(char c)
{
	return c == ' ' || (c >= '\t' && c <= '\r');
}

} // namespace

// Takes `gone` bytes away at `at` and puts `text` there, which may be a part of this string.
bool BString::Splice(int32 at, int32 gone, std::string_view text)
{
	const int32 length = Length();
	const int64 to = int64(length) - gone + int64(std::min<size_t>(text.size(), size_t(kMost)));
	if (text.size() > size_t(kMost) || to > kMost) {
		return false;
	}
	const bool own = fText != nullptr && !std::less<const char*>()(text.data(), fText) &&
	                 std::less<const char*>()(text.data(), fText + length);
	if (fText == nullptr || to > head(fText)->room || (own && !text.empty())) {
		const int64 room =
		    std::min(kMost, std::max(to, int64(length) + (to > length ? length / 2 : 0)));
		if (to == 0) {
			return true; // and there was none
		}
		auto* const h = static_cast<Head*>(std::malloc(sizeof(Head) + size_t(room) + 1));
		if (h == nullptr) {
			return false;
		}
		h->room = int32(room);
		char* const next = reinterpret_cast<char*>(h + 1);
		const char* const old = String();
		std::memcpy(next, old, size_t(at));
		if (!text.empty()) {
			std::memcpy(next + at, text.data(), text.size());
		}
		std::memcpy(next + at + text.size(), old + at + gone, size_t(length - at - gone));
		if (fText != nullptr) {
			std::free(head(fText));
		}
		fText = next;
	} else {
		std::memmove(fText + at + text.size(), fText + at + gone, size_t(length - at - gone));
		if (!text.empty()) {
			std::memcpy(fText + at, text.data(), text.size());
		}
	}
	head(fText)->length = int32(to);
	fText[to] = 0;
	return true;
}

BString::BString(const char* text)
{
	SetTo(text);
}
BString::BString(const char* text, int32 max_length)
{
	SetTo(text, max_length);
}
BString::BString(std::string_view text)
{
	SetTo(text);
}
BString::BString(const BString& other)
{
	SetTo(std::string_view(other));
}
BString::BString(BString&& other) noexcept : fText(std::exchange(other.fText, nullptr))
{
}
BString::~BString()
{
	if (fText != nullptr) {
		std::free(head(fText));
	}
}
BString& BString::operator=(const BString& other)
{
	return this == &other ? *this : SetTo(std::string_view(other));
}
BString& BString::operator=(BString&& other) noexcept
{
	std::swap(fText, other.fText);
	return *this;
}
BString& BString::operator=(const char* text)
{
	return SetTo(text);
}
BString& BString::operator=(std::string_view text)
{
	return SetTo(text);
}

const char* BString::String() const
{
	return fText == nullptr ? "" : fText;
}
int32 BString::Length() const
{
	return fText == nullptr ? 0 : head(fText)->length;
}
int32 BString::CountChars() const
{
	const std::string_view s = *this;
	return int32(
	    std::count_if(s.begin(), s.end(), [](char c) { return (uint8(c) & 0xC0U) != 0x80; }));
}
char BString::ByteAt(int32 index) const
{
	return index < 0 || index >= Length() ? char(0) : fText[index];
}

BString& BString::SetTo(const char* text)
{
	return SetTo(view(text));
}
BString& BString::SetTo(const char* text, int32 max_length)
{
	return SetTo(view(text, max_length));
}
BString& BString::SetTo(std::string_view text)
{
	Splice(0, Length(), text);
	return *this;
}
BString& BString::SetToFormat(const char* format, ...)
{
	va_list args;
	va_start(args, format);
	char* text = nullptr;
	const int n = vasprintf(&text, format, args);
	va_end(args);
	if (n >= 0) {
		SetTo(std::string_view(text, size_t(n)));
		std::free(text);
	}
	return *this;
}
BString& BString::Append(std::string_view text)
{
	Splice(Length(), 0, text);
	return *this;
}
BString& BString::Append(char c, int32 count)
{
	if (count > 0) {
		const int32 length = Length();
		char* const to = LockBuffer(length > INT32_MAX - count ? INT32_MAX : length + count);
		if (to != nullptr) {
			std::memset(to + length, c, size_t(count));
			UnlockBuffer(length + count);
		}
	}
	return *this;
}
BString& BString::Prepend(std::string_view text)
{
	Splice(0, 0, text);
	return *this;
}
BString& BString::Insert(std::string_view text, int32 position)
{
	if (position >= 0 && position <= Length()) {
		Splice(position, 0, text);
	}
	return *this;
}
BString& BString::Truncate(int32 length)
{
	return Remove(std::max(length, 0), INT32_MAX);
}
BString& BString::Remove(int32 from, int32 length)
{
	if (from >= 0 && from < Length() && length > 0) {
		Splice(from, std::min(length, Length() - from), {});
	}
	return *this;
}
BString& BString::Trim()
{
	int32 end = Length();
	while (end > 0 && blank(fText[end - 1])) {
		end--;
	}
	int32 from = 0;
	while (from < end && blank(fText[from])) {
		from++;
	}
	return Truncate(end).Remove(0, from);
}
BString& BString::ToLower()
{
	std::transform(fText, fText + Length(), fText, low);
	return *this;
}
BString& BString::ToUpper()
{
	std::transform(fText, fText + Length(), fText,
	               [](char c) { return c >= 'a' && c <= 'z' ? char(c - 32) : c; });
	return *this;
}
BString& BString::ReplaceAll(std::string_view what, std::string_view with)
{
	if (what.empty()) {
		return *this;
	}
	BString out;
	const std::string_view from = *this;
	size_t at = 0;
	size_t length = 0;
	for (size_t next = 0; (next = from.find(what, at)) != std::string_view::npos;) {
		out.Append(from.substr(at, next - at)).Append(with);
		length += next - at + with.size();
		at = next + what.size();
	}
	out.Append(from.substr(at));
	if (size_t(out.Length()) == length + from.size() - at) { // there was memory
		*this = std::move(out);
	}
	return *this;
}
BString& BString::operator<<(const char* text)
{
	return Append(view(text));
}
BString& BString::operator<<(int32 value)
{
	return *this << int64(value);
}
BString& BString::operator<<(uint32 value)
{
	return *this << uint64(value);
}
BString& BString::operator<<(int64 value)
{
	char text[24];
	return Append({text, size_t(std::snprintf(text, sizeof text, "%" B_PRId64, value))});
}
BString& BString::operator<<(uint64 value)
{
	char text[24];
	return Append({text, size_t(std::snprintf(text, sizeof text, "%" B_PRIu64, value))});
}
BString& BString::operator<<(double value)
{
	char text[32];
	return Append({text, size_t(std::snprintf(text, sizeof text, "%g", value))});
}

int32 BString::FindFirst(std::string_view text, int32 from) const
{
	const size_t at =
	    from < 0 ? std::string_view::npos : std::string_view(*this).find(text, size_t(from));
	return at == std::string_view::npos ? B_ERROR : int32(at);
}
int32 BString::FindLast(std::string_view text) const
{
	const size_t at = std::string_view(*this).rfind(text);
	return at == std::string_view::npos ? B_ERROR : int32(at);
}
bool BString::StartsWith(std::string_view text) const
{
	return std::string_view(*this).starts_with(text);
}
bool BString::EndsWith(std::string_view text) const
{
	return std::string_view(*this).ends_with(text);
}
int BString::Compare(std::string_view text) const
{
	return std::string_view(*this).compare(text);
}
int BString::ICompare(std::string_view text) const
{
	const std::string_view s = *this;
	const size_t n = std::min(s.size(), text.size());
	for (size_t i = 0; i < n; i++) {
		if (low(s[i]) != low(text[i])) {
			return uint8(low(s[i])) < uint8(low(text[i])) ? -1 : 1;
		}
	}
	return s.size() == text.size() ? 0 : s.size() < text.size() ? -1 : 1;
}

char* BString::LockBuffer(int32 max_length)
{
	const int32 length = Length();
	const int32 room = std::max(max_length, length);
	if (fText == nullptr || head(fText)->room < room) {
		if (room > kMost) {
			return nullptr;
		}
		auto* const h = static_cast<Head*>(std::realloc(fText == nullptr ? nullptr : head(fText),
		                                                sizeof(Head) + size_t(room) + 1));
		if (h == nullptr) {
			return nullptr;
		}
		*h = {length, room};
		fText = reinterpret_cast<char*>(h + 1);
		fText[length] = 0;
	}
	return fText;
}
BString& BString::UnlockBuffer(int32 length)
{
	if (fText != nullptr) {
		Head* const h = head(fText);
		h->length = length < 0 ? int32(strnlen(fText, size_t(h->room))) : std::min(length, h->room);
		fText[h->length] = 0;
	}
	return *this;
}
