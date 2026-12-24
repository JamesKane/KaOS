// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BStringList. A list that has never had a string has no memory. Every change is made in a copy or
// after the last thing that can fail.
#include <StringList.h>
#include <TypeConstants.h>
#include <algorithm>
#include <cstring>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

struct BStringList::Row {
	std::vector<BString> strings;
};

namespace {

// A BString's copy does not throw: it is empty if there was no memory.
bool copied(const BString& from, const BString& to)
{
	return from.Length() == to.Length();
}
bool same(const BString& a, const BString& b, bool ignore_case)
{
	return a.Length() == b.Length() && (ignore_case ? a.ICompare(b) : a.Compare(b)) == 0;
}
template <class F> bool with_memory(F&& f)
{
	try {
		return std::forward<F>(f)();
	} catch (const std::bad_alloc&) {
		return false;
	} catch (const std::length_error&) {
		return false;
	}
}

} // namespace

BStringList::BStringList(int32 /*count*/)
{
}
BStringList::BStringList(const BStringList& other) : BFlattenable(other)
{
	(void)Add(other);
}
BStringList::BStringList(BStringList&& other) noexcept : fRow(std::exchange(other.fRow, nullptr))
{
}
BStringList::~BStringList()
{
	delete fRow;
}
BStringList& BStringList::operator=(const BStringList& other)
{
	if (this != &other) {
		BStringList copy(other);
		if (copy.CountStrings() == other.CountStrings()) {
			std::swap(fRow, copy.fRow);
		}
	}
	return *this;
}
BStringList& BStringList::operator=(BStringList&& other) noexcept
{
	std::swap(fRow, other.fRow);
	return *this;
}
bool BStringList::operator==(const BStringList& other) const
{
	const int32 count = CountStrings();
	if (count != other.CountStrings()) {
		return false;
	}
	for (int32 i = 0; i < count; i++) {
		if (!same(fRow->strings[size_t(i)], other.fRow->strings[size_t(i)], false)) {
			return false;
		}
	}
	return true;
}

bool BStringList::Add(const BString& string, int32 index)
{
	const int32 count = CountStrings();
	if (index < 0 || index > count || count == INT32_MAX) {
		return false;
	}
	return with_memory([&] {
		BString copy(string); // it may be one of this list's
		if (!copied(string, copy)) {
			return false;
		}
		if (fRow == nullptr) {
			fRow = new Row;
		}
		fRow->strings.insert(fRow->strings.begin() + index, std::move(copy));
		return true;
	});
}
bool BStringList::Add(const BString& string)
{
	return Add(string, CountStrings());
}
bool BStringList::Add(const BStringList& list, int32 index)
{
	const int32 count = CountStrings(), more = list.CountStrings();
	if (index < 0 || index > count || more > INT32_MAX - count) {
		return false;
	}
	if (more == 0) {
		return true;
	}
	return with_memory([&] {
		std::vector<BString> copy(list.fRow->strings); // it may be this one
		if (!std::equal(copy.begin(), copy.end(), list.fRow->strings.begin(), copied)) {
			return false;
		}
		if (fRow == nullptr) {
			fRow = new Row;
		}
		fRow->strings.insert(fRow->strings.begin() + index, std::make_move_iterator(copy.begin()),
		                     std::make_move_iterator(copy.end()));
		return true;
	});
}
bool BStringList::Add(const BStringList& list)
{
	return Add(list, CountStrings());
}
bool BStringList::Remove(const BString& string, bool ignore_case)
{
	if (fRow == nullptr) {
		return false;
	}
	// It may be one of this list's, and those move.
	// NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
	const BString what(string);
	return std::erase_if(fRow->strings,
	                     [&](const BString& s) { return same(s, what, ignore_case); }) != 0;
}
void BStringList::Remove(const BStringList& list, bool ignore_case)
{
	if (this == &list) {
		return MakeEmpty();
	}
	if (fRow != nullptr) {
		std::erase_if(fRow->strings,
		              [&](const BString& s) { return list.HasString(s, ignore_case); });
	}
}
BString BStringList::Remove(int32 index)
{
	BString out;
	if (index >= 0 && index < CountStrings()) {
		out = std::move(fRow->strings[size_t(index)]);
		fRow->strings.erase(fRow->strings.begin() + index);
	}
	return out;
}
bool BStringList::Remove(int32 index, int32 count)
{
	const int32 all = CountStrings();
	if (index < 0 || count < 0 || index > all) {
		return false;
	}
	if (count != 0 && index != all) {
		const auto from = fRow->strings.begin() + index;
		fRow->strings.erase(from, from + std::min(count, all - index));
	}
	return true;
}
bool BStringList::Replace(int32 index, const BString& string)
{
	if (index < 0 || index >= CountStrings()) {
		return false;
	}
	BString copy(string);
	if (!copied(string, copy)) {
		return false;
	}
	fRow->strings[size_t(index)] = std::move(copy);
	return true;
}
void BStringList::MakeEmpty()
{
	delete std::exchange(fRow, nullptr);
}

void BStringList::Sort(bool ignore_case)
{
	if (fRow != nullptr) {
		std::sort(fRow->strings.begin(), fRow->strings.end(),
		          [=](const BString& a, const BString& b) {
			          const int order = ignore_case ? a.ICompare(b) : 0;
			          return (order != 0 ? order : a.Compare(b)) < 0;
		          });
	}
}
bool BStringList::Swap(int32 a, int32 b)
{
	const int32 count = CountStrings();
	if (a < 0 || b < 0 || a >= count || b >= count) {
		return false;
	}
	std::swap(fRow->strings[size_t(a)], fRow->strings[size_t(b)]);
	return true;
}
bool BStringList::Move(int32 from, int32 to)
{
	const int32 count = CountStrings();
	if (from < 0 || to < 0 || from >= count || to >= count) {
		return false;
	}
	const auto all = fRow->strings.begin();
	if (from < to) {
		std::rotate(all + from, all + from + 1, all + to + 1);
	} else {
		std::rotate(all + to, all + from, all + from + 1);
	}
	return true;
}

BString BStringList::StringAt(int32 index) const
{
	return index < 0 || index >= CountStrings() ? BString() : fRow->strings[size_t(index)];
}
bool BStringList::HasString(const BString& string, bool ignore_case) const
{
	return IndexOf(string, ignore_case) >= 0;
}
int32 BStringList::IndexOf(const BString& string, bool ignore_case) const
{
	for (int32 i = 0, count = CountStrings(); i < count; i++) {
		if (same(fRow->strings[size_t(i)], string, ignore_case)) {
			return i;
		}
	}
	return -1;
}
int32 BStringList::CountStrings() const
{
	return fRow == nullptr ? 0 : int32(fRow->strings.size());
}
BString BStringList::Join(std::string_view separator, int32 most) const
{
	const int32 count = most < 0 ? CountStrings() : std::min(most, CountStrings());
	size_t length = 0;
	for (int32 i = 0; i < count; i++) {
		length += size_t(fRow->strings[size_t(i)].Length()) + (i != 0 ? separator.size() : 0);
	}
	BString out;
	if (length == 0 || length >= size_t(INT32_MAX) || out.LockBuffer(int32(length)) == nullptr) {
		return out;
	}
	out.UnlockBuffer(0);
	for (int32 i = 0; i < count; i++) {
		out.Append(i != 0 ? separator : std::string_view()).Append(fRow->strings[size_t(i)]);
	}
	return out;
}

void BStringList::DoForEach(bool (*function)(const BString&)) const
{
	for (int32 i = 0; i < CountStrings() && !function(fRow->strings[size_t(i)]); i++) {
	}
}
void BStringList::DoForEach(bool (*function)(const BString&, void*), void* argument) const
{
	for (int32 i = 0; i < CountStrings() && !function(fRow->strings[size_t(i)], argument); i++) {
	}
}

bool BStringList::IsFixedSize() const
{
	return false;
}
type_code BStringList::TypeCode() const
{
	return B_STRING_LIST_TYPE;
}
ssize_t BStringList::FlattenedSize() const
{
	ssize_t size = 0;
	for (int32 i = 0, count = CountStrings(); i < count; i++) {
		size += fRow->strings[size_t(i)].Length() + ssize_t{1};
	}
	return size;
}
status_t BStringList::Flatten(void* buffer, ssize_t size) const
{
	const ssize_t need = FlattenedSize();
	if (size < need) {
		return B_NO_MEMORY;
	}
	if (need == 0) {
		return B_OK;
	}
	if (buffer == nullptr) {
		return B_BAD_VALUE;
	}
	char* to = static_cast<char*>(buffer);
	for (int32 i = 0, count = CountStrings(); i < count; i++) {
		const std::string_view s = fRow->strings[size_t(i)];
		if (s.find('\0') != std::string_view::npos) {
			return B_BAD_VALUE;
		}
		std::memcpy(to, s.data(), s.size());
		to[s.size()] = 0;
		to += s.size() + 1;
	}
	return B_OK;
}
status_t BStringList::Unflatten(type_code code, const void* buffer, ssize_t size)
{
	const char* const from = static_cast<const char*>(buffer);
	if (code != B_STRING_LIST_TYPE || size < 0 || (size != 0 && from == nullptr) ||
	    (size != 0 && from[size - 1] != 0)) {
		return B_BAD_VALUE;
	}
	BStringList list;
	for (std::string_view rest(from, size_t(size)); !rest.empty();) {
		const std::string_view one = rest.substr(0, rest.find('\0'));
		const BString string(one);
		if (size_t(string.Length()) != one.size() || !list.Add(string)) {
			return B_NO_MEMORY;
		}
		rest.remove_prefix(one.size() + 1);
	}
	std::swap(fRow, list.fRow);
	return B_OK;
}
