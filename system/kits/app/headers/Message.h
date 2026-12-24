/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BMessage (LLD-04.1): fields with names, each a list of items of one type. One thread at a time.
 *
 * What Find*() gives by pointer lies in the message, and holds until the field or the message is
 * changed or deleted. Every call that finds no memory answers B_NO_MEMORY and leaves the message as
 * it was.
 */
#ifndef _MESSAGE_H
#define _MESSAGE_H

#include <Alignment.h>
#include <AppDefs.h>
#include <DataIO.h>
#include <Entry.h>
#include <Flattenable.h>
#include <GraphicsDefs.h>
#include <Messenger.h>
#include <Node.h>
#include <OS.h>
#include <Rect.h>
#include <String.h>
#include <TypeConstants.h>
#include <string_view>

class BStringList;

#define B_FIELD_NAME_LENGTH 255
#define B_PROPERTY_NAME_LENGTH 255

enum {
	B_NO_SPECIFIER = 0,
	B_DIRECT_SPECIFIER = 1,
	B_INDEX_SPECIFIER,
	B_REVERSE_INDEX_SPECIFIER,
	B_RANGE_SPECIFIER,
	B_REVERSE_RANGE_SPECIFIER,
	B_NAME_SPECIFIER,
	B_ID_SPECIFIER,

	B_SPECIFIERS_END = 128
	/* a program's own begin at B_SPECIFIERS_END + 1 */
};

namespace BPrivate {
struct MessageAccess;
struct MessageData;
} // namespace BPrivate

class B_PUBLIC BMessage
{
  public:
	uint32 what = 0;

	BMessage();
	explicit BMessage(uint32 what);
	BMessage(const BMessage& other);     /* without a debt: only the original owes a reply */
	BMessage(BMessage&& other) noexcept; /* `other` is empty then */
	virtual ~BMessage();
	BMessage& operator=(const BMessage& other);
	BMessage& operator=(BMessage&& other) noexcept;

	/* Which fields there are. B_ANY_TYPE counts all. */
	status_t GetInfo(type_code type, int32 index, char** name, type_code* type_found,
	                 int32* count = nullptr) const;
	status_t GetInfo(const char* name, type_code* type, int32* count = nullptr) const;
	status_t GetInfo(const char* name, type_code* type, bool* fixed_size) const;
	status_t GetInfo(const char* name, type_code* type, int32* count, bool* fixed_size) const;
	int32 CountNames(type_code type) const;
	bool IsEmpty() const;
	bool IsSystem() const;
	void PrintToStream() const;
	bool HasSameData(const BMessage& other, bool ignore_field_order = true,
	                 bool deep = false) const;

	status_t Rename(const char* from, const char* to); /* B_NAME_IN_USE */
	status_t RemoveData(const char* name, int32 index = 0);
	status_t RemoveName(const char* name);
	status_t MakeEmpty();
	status_t Append(const BMessage& message);

	/*
	 * The one flat form of LLD-04.1 §3. It has no capabilities: what comes back holds messengers
	 * that are not valid and refs that open nothing. B_BAD_TYPE: it holds a pointer.
	 */
	ssize_t FlattenedSize() const;
	status_t Flatten(char* buffer, ssize_t size) const;
	status_t Flatten(BDataIO* stream, ssize_t* size = nullptr) const;
	status_t Unflatten(const void* bytes, size_t size); /* B_NOT_A_MESSAGE, and empty then */
	status_t Unflatten(BDataIO* stream);

	/* Any type but those with capabilities. An item of a known type has that type's size. */
	status_t AddData(const char* name, type_code type, const void* data, ssize_t size,
	                 bool is_fixed_size = true, int32 count = 1);
	status_t FindData(const char* name, type_code type, const void** data, ssize_t* size) const;
	status_t FindData(const char* name, type_code type, int32 index, const void** data,
	                  ssize_t* size) const;
	status_t ReplaceData(const char* name, type_code type, const void* data, ssize_t size);
	status_t ReplaceData(const char* name, type_code type, int32 index, const void* data,
	                     ssize_t size);
	bool HasData(const char* name, type_code type, int32 index = 0) const;

/*
 * For each type T, called N: AddN(name, value), FindN(name, T*), FindN(name, index, T*),
 * ReplaceN(name, value), ReplaceN(name, index, value), HasN(name, index = 0). A find that fails
 * sets the value to T's zero.
 */
#define _B_MESSAGE_VALUE(N, T, Zero)                                                               \
	status_t Add##N(const char* name, T value);                                                    \
	status_t Add##N(std::string_view name, T value);                                               \
	status_t Find##N(const char* name, T* value) const;                                            \
	status_t Find##N(const char* name, int32 index, T* value) const;                               \
	status_t Find##N(std::string_view name, T* value) const;                                       \
	status_t Replace##N(const char* name, T value);                                                \
	status_t Replace##N(const char* name, int32 index, T value);                                   \
	bool Has##N(const char* name, int32 index = 0) const;                                          \
	/* The item, or what the caller says if there is none; Set makes it the only one. */           \
	T Get##N(const char* name, T otherwise = Zero) const;                                          \
	T Get##N(const char* name, int32 index, T otherwise) const;                                    \
	status_t Set##N(const char* name, T value);

	_B_MESSAGE_VALUE(Bool, bool, false)
	_B_MESSAGE_VALUE(Int8, int8, 0)
	_B_MESSAGE_VALUE(UInt8, uint8, 0)
	_B_MESSAGE_VALUE(Int16, int16, 0)
	_B_MESSAGE_VALUE(UInt16, uint16, 0)
	_B_MESSAGE_VALUE(Int32, int32, 0)
	_B_MESSAGE_VALUE(UInt32, uint32, 0)
	_B_MESSAGE_VALUE(Int64, int64, 0)
	_B_MESSAGE_VALUE(UInt64, uint64, 0)
	_B_MESSAGE_VALUE(Float, float, 0)
	_B_MESSAGE_VALUE(Double, double, 0)
	_B_MESSAGE_VALUE(Point, BPoint, BPoint())
	_B_MESSAGE_VALUE(Rect, BRect, BRect())
	_B_MESSAGE_VALUE(Size, BSize, BSize())
	_B_MESSAGE_VALUE(Alignment, BAlignment, BAlignment())
	_B_MESSAGE_VALUE(Color, rgb_color, rgb_color())
#undef _B_MESSAGE_VALUE

	status_t AddString(const char* name, const char* string);
	status_t AddString(const char* name, const BString& string);
	status_t AddString(std::string_view name, std::string_view string); /* without a NUL inside */
	/* All of them, or none if one is refused. */
	status_t AddStrings(const char* name, const BStringList& strings);
	status_t FindString(const char* name, const char** string) const;
	status_t FindString(const char* name, int32 index, const char** string) const;
	status_t FindString(const char* name, BString* string) const;
	status_t FindString(const char* name, int32 index, BString* string) const;
	status_t FindString(std::string_view name, std::string_view* string) const;
	status_t FindStrings(const char* name,
	                     BStringList* strings) const; /* in place of what it had */
	status_t ReplaceString(const char* name, const char* string);
	status_t ReplaceString(const char* name, int32 index, const char* string);
	status_t ReplaceString(const char* name, const BString& string);
	status_t ReplaceString(const char* name, int32 index, const BString& string);
	bool HasString(const char* name, int32 index = 0) const;
	const char* GetString(const char* name, const char* otherwise = nullptr) const;
	const char* GetString(const char* name, int32 index, const char* otherwise) const;
	status_t SetString(const char* name, const char* string);
	status_t SetString(const char* name, const BString& string);

	/* A copy. B_BAD_TYPE: the message holds a pointer. */
	status_t AddMessage(const char* name, const BMessage* message);
	status_t FindMessage(const char* name, BMessage* message) const;
	status_t FindMessage(const char* name, int32 index, BMessage* message) const;
	status_t ReplaceMessage(const char* name, const BMessage* message);
	status_t ReplaceMessage(const char* name, int32 index, const BMessage* message);
	bool HasMessage(const char* name, int32 index = 0) const;

	status_t AddFlat(const char* name, const BFlattenable* object, int32 count = 1);
	status_t FindFlat(const char* name, BFlattenable* object) const;
	status_t FindFlat(const char* name, int32 index, BFlattenable* object) const;
	status_t ReplaceFlat(const char* name, const BFlattenable* object);
	status_t ReplaceFlat(const char* name, int32 index, const BFlattenable* object);
	bool HasFlat(const char* name, const BFlattenable* object) const;
	bool HasFlat(const char* name, int32 index, const BFlattenable* object) const;

	/* Within the team only: a message with a pointer is not flattened and leaves for nobody. */
	status_t AddPointer(const char* name, const void* pointer);
	status_t FindPointer(const char* name, void** pointer) const;
	status_t FindPointer(const char* name, int32 index, void** pointer) const;
	status_t ReplacePointer(const char* name, const void* pointer);
	status_t ReplacePointer(const char* name, int32 index, const void* pointer);
	bool HasPointer(const char* name, int32 index = 0) const;
	void* GetPointer(const char* name, const void* otherwise = nullptr) const;

	/* The numbers, the name, and what opens it, if the ref has that. */
	status_t AddRef(const char* name, const entry_ref* ref);
	status_t FindRef(const char* name, entry_ref* ref) const;
	status_t FindRef(const char* name, int32 index, entry_ref* ref) const;
	status_t ReplaceRef(const char* name, const entry_ref* ref);
	status_t ReplaceRef(const char* name, int32 index, const entry_ref* ref);
	bool HasRef(const char* name, int32 index = 0) const;
	status_t AddNodeRef(const char* name, const node_ref* ref);
	status_t FindNodeRef(const char* name, node_ref* ref) const;
	status_t FindNodeRef(const char* name, int32 index, node_ref* ref) const;
	status_t ReplaceNodeRef(const char* name, const node_ref* ref);
	status_t ReplaceNodeRef(const char* name, int32 index, const node_ref* ref);
	bool HasNodeRef(const char* name, int32 index = 0) const;

	/*
	 * Kernel objects. The message has a copy of its own, for which the handle needs the right
	 * GRANT. Find lends it: it lives as long as the message has it. Take gives it, and it is the
	 * caller's to close; B_BUSY if a copy of the message shares it. What came from another team may
	 * be of any kind: ask the kernel (cap_info) before you use it.
	 */
	status_t AddHandle(const char* name, uint64 handle);
	status_t FindHandle(const char* name, uint64* handle) const;
	status_t FindHandle(const char* name, int32 index, uint64* handle) const;
	status_t TakeHandle(const char* name, uint64* handle);
	status_t TakeHandle(const char* name, int32 index, uint64* handle);
	bool HasHandle(const char* name, int32 index = 0) const;

	/* One that does not reach the receiver, or was read from a file, comes out as not valid. */
	status_t AddMessenger(const char* name, BMessenger messenger);
	status_t FindMessenger(const char* name, BMessenger* messenger) const;
	status_t FindMessenger(const char* name, int32 index, BMessenger* messenger) const;
	status_t ReplaceMessenger(const char* name, BMessenger messenger);
	status_t ReplaceMessenger(const char* name, int32 index, BMessenger messenger);
	bool HasMessenger(const char* name, int32 index = 0) const;

	/* Where it came from. A copy says the same, but nobody waits for its answer. */
	bool WasDelivered() const;
	bool IsReply() const;
	bool IsSourceWaiting() const; /* a thread waits for the answer */
	bool IsSourceRemote() const;
	BMessenger ReturnAddress() const;
	const BMessage* Previous() const; /* of an answer that nobody waited for: what it answers */
	bool WasDropped() const;
	BPoint DropPoint(BPoint* offset = nullptr) const;

	/*
	 * B_BAD_REPLY: the message was never delivered. B_DUPLICATE_REPLY: its one answer was given. A
	 * message that is deleted unanswered while somebody waits answers B_NO_REPLY.
	 */
	status_t SendReply(uint32 command, BHandler* reply_to = nullptr);
	status_t SendReply(BMessage* reply, BHandler* reply_to = nullptr,
	                   bigtime_t timeout = B_INFINITE_TIMEOUT);
	status_t SendReply(BMessage* reply, const BMessenger& reply_to,
	                   bigtime_t timeout = B_INFINITE_TIMEOUT);
	/* These wait for an answer to the answer. */
	status_t SendReply(uint32 command, BMessage* reply_to_reply);
	status_t SendReply(BMessage* reply, BMessage* reply_to_reply,
	                   bigtime_t send_timeout = B_INFINITE_TIMEOUT,
	                   bigtime_t reply_timeout = B_INFINITE_TIMEOUT);

	/*
	 * What of the receiver it is about: "Title of Window 0" is added as Title, then Window 0. The
	 * current one is the last at first. Only a delivered message has a current one, and what
	 * `property` gets lies in `specifier`.
	 */
	status_t AddSpecifier(const BMessage* specifier);
	status_t AddSpecifier(const char* property);
	status_t AddSpecifier(const char* property, int32 index);
	status_t AddSpecifier(const char* property, int32 index, int32 range);
	status_t AddSpecifier(const char* property, const char* name);
	status_t SetCurrentSpecifier(int32 index);
	status_t GetCurrentSpecifier(int32* index, BMessage* specifier = nullptr, int32* form = nullptr,
	                             const char** property = nullptr) const;
	bool HasSpecifiers() const;
	status_t PopSpecifier();

  private:
	friend struct BPrivate::MessageAccess;

	BPrivate::MessageData* fData = nullptr;
};

#endif /* _MESSAGE_H */
