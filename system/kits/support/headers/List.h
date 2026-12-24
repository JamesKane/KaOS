/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BList: pointers in a row. It does not own what they point to.
 */
#ifndef _BE_LIST_H
#define _BE_LIST_H

#include <SupportDefs.h>

class B_PUBLIC BList
{
  public:
	explicit BList(int32 block_size = 20); /* the size is taken and ignored */
	BList(const BList& other);
	BList(BList&& other) noexcept;
	virtual ~BList();
	BList& operator=(const BList& other);
	BList& operator=(BList&& other) noexcept;
	bool operator==(const BList& other) const;

	/* False: no such index, or no memory. */
	bool AddItem(void* item, int32 index);
	bool AddItem(void* item);
	bool AddList(const BList* list, int32 index);
	bool AddList(const BList* list);
	bool RemoveItem(void* item);
	void* RemoveItem(int32 index);
	bool RemoveItems(int32 index, int32 count);
	bool ReplaceItem(int32 index, void* item);
	void MakeEmpty();

	void SortItems(int (*compare)(const void*, const void*)); /* of pointers to items */
	bool SwapItems(int32 a, int32 b);
	bool MoveItem(int32 from, int32 to);

	void* ItemAt(int32 index) const; /* null: no such index */
	void* ItemAtFast(int32 index) const;
	void* FirstItem() const { return ItemAt(0); }
	void* LastItem() const { return ItemAt(CountItems() - 1); }
	void* Items() const;

	bool HasItem(const void* item) const { return IndexOf(item) >= 0; }
	int32 IndexOf(const void* item) const; /* -1: not there */
	int32 CountItems() const;
	bool IsEmpty() const { return CountItems() == 0; }

	/* Until the function answers true. */
	void DoForEach(bool (*function)(void* item));
	void DoForEach(bool (*function)(void* item, void* argument), void* argument);

  private:
	struct Row;
	bool Room(int32 more);

	Row* fRow = nullptr;
};

#endif /* _BE_LIST_H */
