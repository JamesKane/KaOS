// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <List.h>
#include <algorithm>
#include <cstdlib>
#include <utility>

struct BList::Row {
	int32 count, room;
	void* items[];
};

BList::BList(int32)
{
}
BList::BList(const BList& other)
{
	(void)AddList(&other);
}
BList::BList(BList&& other) noexcept : fRow(std::exchange(other.fRow, nullptr))
{
}
BList::~BList()
{
	std::free(fRow);
}
BList& BList::operator=(const BList& other)
{
	if (this != &other) {
		MakeEmpty();
		(void)AddList(&other);
	}
	return *this;
}
BList& BList::operator=(BList&& other) noexcept
{
	std::swap(fRow, other.fRow);
	return *this;
}
bool BList::operator==(const BList& other) const
{
	return CountItems() == other.CountItems() &&
	       (IsEmpty() || std::equal(fRow->items, fRow->items + CountItems(), other.fRow->items));
}

bool BList::Room(int32 more)
{
	const int64 count = CountItems();
	const int64 need = count + more;
	if (fRow != nullptr && need <= fRow->room) {
		return true;
	}
	const int64 room = std::max<int64>(need, count + count / 2 + 6);
	if (need > INT32_MAX / 2) {
		return false;
	}
	auto* const row =
	    static_cast<Row*>(std::realloc(fRow, sizeof(Row) + size_t(room) * sizeof(void*)));
	if (row == nullptr) {
		return false;
	}
	row->count = int32(count);
	row->room = int32(room);
	fRow = row;
	return true;
}
bool BList::AddItem(void* item, int32 index)
{
	const int32 count = CountItems();
	if (index < 0 || index > count || !Room(1)) {
		return false;
	}
	void** const at = fRow->items + index;
	std::copy_backward(at, fRow->items + count, fRow->items + count + 1);
	*at = item;
	fRow->count++;
	return true;
}
bool BList::AddItem(void* item)
{
	return AddItem(item, CountItems());
}
bool BList::AddList(const BList* list, int32 index)
{
	const int32 count = CountItems();
	const int32 more = list == nullptr ? 0 : list->CountItems();
	if (list == nullptr || index < 0 || index > count || !Room(more)) {
		return false;
	}
	if (more > 0) {
		if (list == this) {
			const BList copy(*this);
			return copy.CountItems() == more && AddList(&copy, index);
		}
		void** const at = fRow->items + index;
		std::copy_backward(at, fRow->items + count, fRow->items + count + more);
		std::copy_n(list->fRow->items, more, at);
		fRow->count += more;
	}
	return true;
}
bool BList::AddList(const BList* list)
{
	return AddList(list, CountItems());
}
void* BList::RemoveItem(int32 index)
{
	void* const item = ItemAt(index);
	(void)RemoveItems(index, 1);
	return item;
}
bool BList::RemoveItem(void* item)
{
	return RemoveItems(IndexOf(item), 1);
}
bool BList::RemoveItems(int32 index, int32 count)
{
	const int32 all = CountItems();
	if (index < 0 || index >= all || count <= 0) {
		return false;
	}
	count = std::min(count, all - index);
	void** const at = fRow->items + index;
	std::copy(at + count, fRow->items + all, at);
	fRow->count -= count;
	return true;
}
bool BList::ReplaceItem(int32 index, void* item)
{
	if (index < 0 || index >= CountItems()) {
		return false;
	}
	fRow->items[index] = item;
	return true;
}
void BList::MakeEmpty()
{
	std::free(std::exchange(fRow, nullptr));
}

void BList::SortItems(int (*compare)(const void*, const void*))
{
	if (compare != nullptr && !IsEmpty()) {
		std::stable_sort(
		    fRow->items, fRow->items + fRow->count, [&](void* const& a, void* const& b) {
			    return compare(static_cast<const void*>(&a), static_cast<const void*>(&b)) < 0;
		    });
	}
}
bool BList::SwapItems(int32 a, int32 b)
{
	const int32 count = CountItems();
	if (a < 0 || b < 0 || a >= count || b >= count) {
		return false;
	}
	std::swap(fRow->items[a], fRow->items[b]);
	return true;
}
bool BList::MoveItem(int32 from, int32 to)
{
	const int32 count = CountItems();
	if (from < 0 || to < 0 || from >= count || to >= count) {
		return false;
	}
	void** const i = fRow->items;
	if (from < to) {
		std::rotate(i + from, i + from + 1, i + to + 1);
	} else {
		std::rotate(i + to, i + from, i + from + 1);
	}
	return true;
}

void* BList::ItemAt(int32 index) const
{
	return index < 0 || index >= CountItems() ? nullptr : fRow->items[index];
}
void* BList::ItemAtFast(int32 index) const
{
	return fRow->items[index];
}
void* BList::Items() const
{
	return fRow == nullptr ? nullptr : static_cast<void*>(fRow->items);
}
int32 BList::IndexOf(const void* item) const
{
	for (int32 i = 0; i < CountItems(); i++) {
		if (fRow->items[i] == item) {
			return i;
		}
	}
	return -1;
}
int32 BList::CountItems() const
{
	return fRow == nullptr ? 0 : fRow->count;
}

void BList::DoForEach(bool (*function)(void*))
{
	for (int32 i = 0; i < CountItems() && !function(fRow->items[i]); i++) {
	}
}
void BList::DoForEach(bool (*function)(void*, void*), void* argument)
{
	for (int32 i = 0; i < CountItems() && !function(fRow->items[i], argument); i++) {
	}
}
