/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A query (LLD-06.5): what is beneath a directory and has attributes as the predicate says. The
 * predicate is text, or is built in reverse Polish notation as in BeOS. A query asks beneath a
 * directory that the program has: SetDirectory(), or SetVolume() for the volume's root as this
 * program reaches it.
 */
#ifndef _QUERY_H
#define _QUERY_H

#include <EntryList.h>
#include <Messenger.h>
#include <StorageDefs.h>

class BDirectory;
class BString;
class BVolume;
namespace BPrivate {
struct QueryData;
}

typedef enum {
	B_INVALID_OP = 0,
	B_EQ,
	B_GT,
	B_GE,
	B_LT,
	B_LE,
	B_NE,
	B_CONTAINS,
	B_BEGINS_WITH,
	B_ENDS_WITH,
	B_AND = 0x101,
	B_OR,
	B_NOT
} query_op;

/* SetFlags(). */
enum : uint32 {
	B_LIVE_QUERY = 0x00000001,
	/* The query may walk all nodes if no index helps it; without this such a query is refused. */
	B_QUERY_SCAN = 0x00000002,
};

class B_PUBLIC BQuery : public BEntryList
{
  public:
	BQuery();
	~BQuery() override;
	BQuery(const BQuery&) = delete;
	BQuery& operator=(const BQuery&) = delete;

	status_t Clear();

	/* B_NOT_ALLOWED after Fetch(). An error is kept, and Fetch() or GetPredicate() tells it. */
	status_t PushAttr(const char* name);
	status_t PushOp(query_op op);
	status_t PushUInt32(uint32 value);
	status_t PushInt32(int32 value);
	status_t PushUInt64(uint64 value);
	status_t PushInt64(int64 value);
	status_t PushFloat(float value);
	status_t PushDouble(double value);
	/* With `case_insensitive` the operator that follows compares folded text (`~=`). */
	status_t PushString(const char* value, bool case_insensitive = false);
	/*
	 * Seconds since 1970 as a number, or words, by the program's time zone: "now", "today",
	 * "yesterday", "tomorrow", "monday" (the last one before today), "2026-12-24", each of these
	 * days also with a time ("yesterday 14:30"), "3 days ago", "last week". Words stay in the
	 * predicate, as %yesterday%, and become a number at each Fetch(). SetPredicate() takes them
	 * too.
	 */
	status_t PushDate(const char* date);

	status_t SetVolume(const BVolume* volume);
	status_t SetDirectory(const BDirectory* directory);
	status_t SetPredicate(const char* expression);
	/* With a target the query is live: B_QUERY_UPDATE messages come to it after Fetch(). */
	status_t SetTarget(BMessenger target);
	status_t SetFlags(uint32 flags);

	bool IsLive() const;
	status_t GetPredicate(char* buffer, size_t length);
	status_t GetPredicate(BString* predicate);
	size_t PredicateLength();
	dev_t TargetDevice() const;

	/*
	 * B_BAD_VALUE: the predicate is wrong, or it would walk all nodes and B_QUERY_SCAN was not
	 * set; Fault() and FaultPlace() say what and where (LLD-06.5 §4.2). B_BUSY: an index that
	 * it needs is being built.
	 */
	status_t Fetch();
	uint32 Fault() const;
	uint32 FaultPlace() const;

	/* Each has what opens it. An entry from it is that name alone (see BEntry). */
	status_t GetNextEntry(BEntry* entry, bool traverse = false) override;
	status_t GetNextRef(entry_ref* ref) override;
	status_t Rewind() override;    /* B_NOT_SUPPORTED: ask again */
	int32 CountEntries() override; /* B_NOT_SUPPORTED */

  private:
	BPrivate::QueryData* fData;
};

#endif /* _QUERY_H */
