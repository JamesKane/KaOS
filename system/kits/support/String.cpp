// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BString. All changes go through Splice(), which alone knows about memory.
#include <String.h>
#include <StringList.h>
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
int32 place(size_t at)
{
	return at == std::string_view::npos ? B_ERROR : int32(at);
}
// As string_view's find() and rfind(), with ASCII's letters alike.
bool alike(std::string_view s, size_t at, std::string_view text)
{
	return std::equal(text.begin(), text.end(), s.begin() + ptrdiff_t(at),
	                  [](char a, char b) { return low(a) == low(b); });
}
size_t find(std::string_view s, std::string_view text, size_t from, bool ignore_case)
{
	if (!ignore_case) {
		return s.find(text, from);
	}
	for (size_t at = from; text.size() <= s.size() && at <= s.size() - text.size(); at++) {
		if (alike(s, at, text)) {
			return at;
		}
	}
	return std::string_view::npos;
}
// The last one that ends at `before` or earlier.
size_t find_last(std::string_view s, std::string_view text, int32 before, bool ignore_case)
{
	s = s.substr(0, size_t(std::max(before, 0)));
	if (before < 0 || text.size() > s.size()) {
		return std::string_view::npos;
	}
	if (!ignore_case) {
		return s.rfind(text);
	}
	for (size_t at = s.size() - text.size() + 1; at-- != 0;) {
		if (alike(s, at, text)) {
			return at;
		}
	}
	return std::string_view::npos;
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
BString& BString::SetTo(char c, int32 count)
{
	BString next;
	next.Append(c, count);
	if (next.Length() == std::max(count, 0)) {
		*this = std::move(next);
	}
	return *this;
}
BString& BString::Adopt(BString& from)
{
	if (this != &from) {
		SetTo(std::string_view());
		std::swap(fText, from.fText);
	}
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
BString& BString::Append(const char* text, int32 max_length)
{
	return Append(view(text, max_length));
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
BString& BString::Prepend(const char* text, int32 max_length)
{
	return Prepend(view(text, max_length));
}
BString& BString::Prepend(char c, int32 count)
{
	return Insert(c, count, 0);
}
BString& BString::Insert(const char* text, int32 max_length, int32 position)
{
	return Insert(view(text, max_length), position);
}
BString& BString::Insert(char c, int32 count, int32 position)
{
	const BString more = BString().Append(c, count);
	return Insert(std::string_view(more), position);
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
BString& BString::Capitalize()
{
	ToLower();
	if (fText != nullptr && *fText >= 'a' && *fText <= 'z') {
		*fText = char(*fText - 32);
	}
	return *this;
}
BString& BString::CapitalizeEachWord()
{
	ToLower();
	bool inside = false;
	std::transform(fText, fText + Length(), fText, [&](char c) {
		const bool small = c >= 'a' && c <= 'z';
		const char to = small && !inside ? char(c - 32) : c;
		// The bytes of other letters are of the word, and so is an apostrophe.
		inside = small || uint8(c) >= 0x80 || (inside && c == '\'');
		return to;
	});
	return *this;
}

// All of these: the new string is made whole, and taken if there was memory for it.
bool BString::Exchange(std::string_view what, std::string_view with, int32 most, int32 from,
                       bool ignore_case)
{
	if (what.empty() || from < 0 || most <= 0) {
		return true;
	}
	const std::string_view old = *this;
	BString out;
	size_t at = 0, length = 0;
	for (size_t next = size_t(from);
	     most > 0 && (next = find(old, what, next, ignore_case)) != std::string_view::npos;
	     most--) {
		out.Append(old.substr(at, next - at)).Append(with);
		length += next - at + with.size();
		at = next = next + what.size();
	}
	if (at == 0) {
		return true; // nothing is changed
	}
	out.Append(old.substr(at));
	if (size_t(out.Length()) != length + old.size() - at) {
		return false;
	}
	*this = std::move(out);
	return true;
}
BString& BString::RemoveFirst(std::string_view what)
{
	Exchange(what, {}, 1, 0, false);
	return *this;
}
BString& BString::RemoveLast(std::string_view what)
{
	return ReplaceLast(what, {});
}
BString& BString::RemoveAll(std::string_view what)
{
	Exchange(what, {}, INT32_MAX, 0, false);
	return *this;
}
BString& BString::RemoveSet(const char* bytes)
{
	const std::string_view set = view(bytes);
	if (fText != nullptr) {
		const char* const end = std::remove_if(
		    fText, fText + Length(), [&](char c) { return set.find(c) != std::string_view::npos; });
		Truncate(int32(end - fText));
	}
	return *this;
}
BString& BString::ReplaceFirst(std::string_view what, std::string_view with)
{
	Exchange(what, with, 1, 0, false);
	return *this;
}
BString& BString::ReplaceLast(std::string_view what, std::string_view with)
{
	const int32 at = FindLast(what);
	if (at >= 0 && !what.empty()) {
		Splice(at, int32(what.size()), with);
	}
	return *this;
}
BString& BString::ReplaceAll(std::string_view what, std::string_view with)
{
	Exchange(what, with, INT32_MAX, 0, false);
	return *this;
}
BString& BString::ReplaceAll(char what, char with, int32 from)
{
	if (from >= 0 && from < Length()) {
		std::replace(fText + from, fText + Length(), what, with);
	}
	return *this;
}
BString& BString::Replace(std::string_view what, std::string_view with, int32 most, int32 from)
{
	Exchange(what, with, most, from, false);
	return *this;
}
BString& BString::IReplaceFirst(std::string_view what, std::string_view with)
{
	Exchange(what, with, 1, 0, true);
	return *this;
}
BString& BString::IReplaceLast(std::string_view what, std::string_view with)
{
	const int32 at = IFindLast(what);
	if (at >= 0 && !what.empty()) {
		Splice(at, int32(what.size()), with);
	}
	return *this;
}
BString& BString::IReplaceAll(std::string_view what, std::string_view with, int32 from)
{
	Exchange(what, with, INT32_MAX, from, true);
	return *this;
}
BString& BString::IReplace(std::string_view what, std::string_view with, int32 most, int32 from)
{
	Exchange(what, with, most, from, true);
	return *this;
}
BString& BString::ReplaceSet(const char* bytes, char with)
{
	const std::string_view set = view(bytes);
	std::replace_if(
	    fText, fText + Length(), [&](char c) { return set.find(c) != std::string_view::npos; },
	    with);
	return *this;
}
BString& BString::ReplaceSet(const char* bytes, std::string_view with)
{
	const std::string_view old = *this, set = view(bytes);
	BString out;
	size_t length = 0;
	for (size_t at = 0; at < old.size();) {
		const size_t next = std::min(old.find_first_of(set, at), old.size());
		const std::string_view put = next < old.size() ? with : std::string_view();
		out.Append(old.substr(at, next - at)).Append(put);
		length += next - at + put.size();
		at = next + 1;
	}
	if (size_t(out.Length()) == length) {
		*this = std::move(out);
	}
	return *this;
}

BString& BString::CharacterEscape(const char* bytes, char escape)
{
	const std::string_view old = *this, set = view(bytes);
	BString out;
	size_t length = 0;
	for (size_t at = 0; at < old.size();) {
		// What needs none, and then one that does.
		const size_t next = std::min(old.find_first_of(set, at), old.size());
		out.Append(old.substr(at, next - at));
		length += next - at;
		if (next < old.size()) {
			out.Append(escape, 1).Append(old[next], 1);
			length += 2;
		}
		at = next + 1;
	}
	if (size_t(out.Length()) == length) {
		*this = std::move(out);
	}
	return *this;
}
BString& BString::CharacterDeescape(char escape)
{
	int32 to = 0;
	const int32 length = Length();
	for (int32 i = 0; i < length; i++) {
		if (fText[i] == escape && i + 1 < length) {
			i++; // whatever is behind it stays, also another `escape`
		}
		fText[to++] = fText[i];
	}
	return Truncate(to);
}

BString& BString::CopyInto(BString& into, int32 from, int32 length) const
{
	return into.SetTo(Part(from, length));
}
void BString::CopyInto(char* into, int32 from, int32 length) const
{
	const std::string_view part = Part(from, length);
	if (into != nullptr && !part.empty()) {
		std::memcpy(into, part.data(), part.size());
	}
}
BString& BString::MoveInto(BString& into, int32 from, int32 length)
{
	const BString part(Part(from, length));
	if (this != &into && size_t(part.Length()) == Part(from, length).size()) {
		into = part;
		if (into.Length() == part.Length()) {
			Remove(from, length);
		}
	}
	return into;
}
void BString::MoveInto(char* into, int32 from, int32 length)
{
	if (into != nullptr) {
		CopyInto(into, from, length);
		Remove(from, length);
	}
}
bool BString::Split(std::string_view separator, bool no_empty_strings, BStringList& list) const
{
	if (separator.empty()) {
		return false;
	}
	const std::string_view all = *this;
	BStringList parts;
	for (size_t at = 0; at <= all.size();) {
		const size_t next = std::min(all.find(separator, at), all.size());
		const BString part(all.substr(at, next - at));
		if (size_t(part.Length()) != next - at ||
		    (!(no_empty_strings && next == at) && !parts.Add(part))) {
			return false;
		}
		at = next == all.size() ? next + 1 : next + separator.size();
	}
	return list.Add(parts);
}
std::string_view BString::Part(int32 from, int32 length) const
{
	return from < 0 || from >= Length() || length <= 0
	           ? std::string_view()
			   : std::string_view(*this).substr(size_t(from), size_t(length));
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
	return from < 0 ? B_ERROR : place(find(*this, text, size_t(from), false));
}
int32 BString::FindFirst(char c, int32 from) const
{
	return FindFirst(std::string_view(&c, 1), from);
}
int32 BString::FindLast(std::string_view text) const
{
	return FindLast(text, Length());
}
int32 BString::FindLast(std::string_view text, int32 before) const
{
	return place(find_last(*this, text, before, false));
}
int32 BString::FindLast(char c) const
{
	return FindLast(std::string_view(&c, 1), Length());
}
int32 BString::FindLast(char c, int32 before) const
{
	return FindLast(std::string_view(&c, 1), before);
}
int32 BString::IFindFirst(std::string_view text, int32 from) const
{
	return from < 0 ? B_ERROR : place(find(*this, text, size_t(from), true));
}
int32 BString::IFindLast(std::string_view text) const
{
	return IFindLast(text, Length());
}
int32 BString::IFindLast(std::string_view text, int32 before) const
{
	return place(find_last(*this, text, before, true));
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
int BString::Compare(std::string_view text, int32 most) const
{
	const auto n = size_t(std::max(most, 0));
	return std::string_view(*this).substr(0, n).compare(text.substr(0, n));
}
int BString::ICompare(std::string_view text, int32 most) const
{
	const int32 n = std::max(most, 0);
	return BString(std::string_view(*this).substr(0, size_t(n)))
	    .ICompare(text.substr(0, size_t(n)));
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
