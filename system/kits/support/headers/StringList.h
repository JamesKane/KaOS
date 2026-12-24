/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Strings in a row, by value. In a message they are items of one name (BMessage::AddStrings());
 * flattened, one after the other, each with its NUL. A call that finds no memory leaves the list as
 * it was and answers false.
 */
#ifndef _STRING_LIST_H
#define _STRING_LIST_H

#include <Flattenable.h>
#include <String.h>

class B_PUBLIC BStringList : public BFlattenable
{
  public:
	explicit BStringList(int32 count = 20); /* room for so many: it is taken and ignored */
	BStringList(const BStringList& other);
	BStringList(BStringList&& other) noexcept;
	~BStringList() override;
	BStringList& operator=(const BStringList& other);
	BStringList& operator=(BStringList&& other) noexcept;
	bool operator==(const BStringList& other) const;

	bool Add(const BString& string, int32 index);
	bool Add(const BString& string);
	bool Add(const BStringList& list, int32 index);
	bool Add(const BStringList& list);
	bool Remove(const BString& string, bool ignore_case = false); /* wherever it is */
	void Remove(const BStringList& list, bool ignore_case = false);
	BString Remove(int32 index); /* empty: no such index */
	bool Remove(int32 index, int32 count);
	bool Replace(int32 index, const BString& string);
	void MakeEmpty();

	void Sort(bool ignore_case = false);
	bool Swap(int32 a, int32 b);
	bool Move(int32 from, int32 to);

	BString StringAt(int32 index) const; /* empty: no such index */
	BString First() const { return StringAt(0); }
	BString Last() const { return StringAt(CountStrings() - 1); }
	bool HasString(const BString& string, bool ignore_case = false) const;
	int32 IndexOf(const BString& string, bool ignore_case = false) const; /* -1: not there */
	int32 CountStrings() const;
	bool IsEmpty() const { return CountStrings() == 0; }
	/* Empty too if there is no memory for it. */
	BString Join(std::string_view separator, int32 most = -1) const;

	/* Until the function answers true. */
	void DoForEach(bool (*function)(const BString& string)) const;
	void DoForEach(bool (*function)(const BString& string, void* argument), void* argument) const;

	bool IsFixedSize() const override;
	type_code TypeCode() const override;
	ssize_t FlattenedSize() const override;
	/* B_BAD_VALUE: a string has a NUL inside, and would be two. */
	status_t Flatten(void* buffer, ssize_t size) const override;
	status_t Unflatten(type_code code, const void* buffer, ssize_t size) override;

  private:
	struct Row;

	Row* fRow = nullptr;
};

#endif /* _STRING_LIST_H */
