/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A string of bytes, UTF-8 by habit, with a NUL behind it (HLD-11 §4.1). It is one pointer; an
 * empty one has no memory. A call that finds no memory leaves the string as it was. Offsets and
 * lengths count bytes.
 */
#ifndef _BSTRING_H
#define _BSTRING_H

#include <SupportDefs.h>
#include <string_view>

class B_PUBLIC BString
{
  public:
	constexpr BString() = default;
	BString(const char* text);
	BString(const char* text, int32 max_length);
	BString(std::string_view text);
	BString(const BString& other);
	BString(BString&& other) noexcept;
	~BString();
	BString& operator=(const BString& other);
	BString& operator=(BString&& other) noexcept;
	BString& operator=(const char* text);
	BString& operator=(std::string_view text);

	const char* String() const;
	int32 Length() const;
	int32 CountChars() const; /* of UTF-8 */
	bool IsEmpty() const { return Length() == 0; }
	operator std::string_view() const { return {String(), size_t(Length())}; }
	char operator[](int32 index) const { return String()[index]; }
	char ByteAt(int32 index) const; /* 0 outside */

	BString& SetTo(const char* text);
	BString& SetTo(const char* text, int32 max_length);
	BString& SetTo(std::string_view text);
	BString& SetToFormat(const char* format, ...) __attribute__((format(printf, 2, 3)));
	BString& Append(std::string_view text);
	BString& Append(char c, int32 count);
	BString& Prepend(std::string_view text);
	BString& Insert(std::string_view text, int32 position);
	BString& Truncate(int32 length);
	BString& Remove(int32 from, int32 length);
	BString& Trim();
	BString& ToLower(); /* ASCII's letters only */
	BString& ToUpper();
	BString& ReplaceAll(std::string_view what, std::string_view with);
	BString& operator+=(std::string_view text) { return Append(text); }
	BString& operator+=(char c) { return Append(c, 1); }
	BString& operator<<(std::string_view text) { return Append(text); }
	BString& operator<<(const char* text);
	BString& operator<<(char c) { return Append(c, 1); }
	BString& operator<<(int32 value);
	BString& operator<<(uint32 value);
	BString& operator<<(int64 value);
	BString& operator<<(uint64 value);
	BString& operator<<(double value);

	/* Where it begins, or B_ERROR. */
	int32 FindFirst(std::string_view text, int32 from = 0) const;
	int32 FindLast(std::string_view text) const;
	bool StartsWith(std::string_view text) const;
	bool EndsWith(std::string_view text) const;
	int Compare(std::string_view text) const;
	int ICompare(std::string_view text) const; /* ASCII's letters alike */

	/* Room for `max_length` bytes and a NUL to write into; the string is what is there after
	 * UnlockBuffer(). Null if there is no memory, and then there is nothing to unlock. */
	char* LockBuffer(int32 max_length);
	BString& UnlockBuffer(int32 length = -1);

	friend bool operator==(const BString& a, const BString& b) { return a.Compare(b) == 0; }
	friend bool operator==(const BString& a, const char* b) { return a.Compare(b) == 0; }
	friend auto operator<=>(const BString& a, const BString& b) { return a.Compare(b) <=> 0; }
	friend auto operator<=>(const BString& a, const char* b) { return a.Compare(b) <=> 0; }

  private:
	bool Splice(int32 at, int32 gone, std::string_view text);

	char* fText = nullptr; /* its length and its room stand before it */
};

#endif /* _BSTRING_H */
