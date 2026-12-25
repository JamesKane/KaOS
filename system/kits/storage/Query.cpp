// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BQuery (LLD-06.5 §5): the predicate's text, built as BeOS built it; QUERY and QUERY_NEXT; and
// for a live one the kit's thread of notices.
#include "../app/message/caps.hpp"
#include "private/dates.hpp"
#include "private/monitor.hpp"

#include <Directory.h>
#include <Entry.h>
#include <OS.h>
#include <Query.h>
#include <String.h>
#include <Volume.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace BPrivate::Storage;

namespace BPrivate {

struct QueryData {
	// The stack of the reverse Polish notation: texts, and for a value whether it was pushed as
	// one to compare without case.
	struct Item {
		std::string text;
		bool value = false, string = false, folded = false;
	};
	std::vector<Item> stack;
	std::string predicate;
	status_t pushed = B_OK; // the first error of a Push
	Fid directory;          // beneath it is asked
	uint32 flags = 0;
	BMessenger target;
	bool fetched = false, ended = false;
	uint64 number = 0;
	kaos::fs::Query answer;
	Monitor::Live* live = nullptr;
	std::vector<std::byte> piece;
	size_t at = 0, size = 0;
};

} // namespace BPrivate

using BPrivate::QueryData;

namespace {

constexpr size_t kPiece = 8192;

// A string as the language has it between quotes. With `pattern` its own signs are no pattern.
std::string quoted(const std::string& text, bool pattern, const char* before, const char* after)
{
	std::string out = "\"";
	out += before;
	for (const char c : text) {
		if (c == '"' || c == '\\' || (pattern && std::strchr("*?[]^", c) != nullptr)) {
			out += '\\';
		}
		out += c;
	}
	out += after;
	return out + "\"";
}

status_t push(QueryData& d, QueryData::Item item)
{
	if (d.fetched) {
		return B_NOT_ALLOWED;
	}
	d.stack.push_back(std::move(item));
	return B_OK;
}

status_t number(QueryData& d, const char* format, auto value)
{
	char text[48];
	(void)std::snprintf(text, sizeof text, format, value);
	return push(d, {.text = text, .value = true});
}

// The stack as text. An error: something is left over, or is missing.
status_t build(QueryData& d)
{
	if (d.pushed != B_OK) {
		return d.pushed;
	}
	if (d.stack.empty()) {
		return d.predicate.empty() ? B_NO_INIT : B_OK;
	}
	if (d.stack.size() != 1 || d.stack[0].value) {
		return B_BAD_VALUE;
	}
	d.predicate = d.stack[0].text;
	d.stack.clear();
	return B_OK;
}

void end(QueryData& d)
{
	if (d.fetched && d.number != 0) { // at its end too: the server keeps it for its tokens
		if (kaos::fs::Session* const s = session(d.directory.volume); s != nullptr) {
			(void)s->query_close(me(), d.number);
		}
	}
	if (d.live != nullptr) {
		BPrivate::Monitor::remove(d.live);
		delete d.live;
		d.live = nullptr;
	}
	d.fetched = d.ended = false;
	d.number = 0;
	d.at = d.size = 0;
}

} // namespace

BQuery::BQuery() : fData(new QueryData)
{
}
BQuery::~BQuery()
{
	(void)Clear();
	delete fData;
}

status_t BQuery::Clear()
{
	end(*fData);
	close(fData->directory);
	*fData = {};
	return B_OK;
}

status_t BQuery::PushAttr(const char* name)
{
	if (name == nullptr || name[0] == 0) {
		return fData->pushed = B_BAD_VALUE;
	}
	// Between quotes always: a name may have any sign in it.
	return push(*fData, {.text = quoted(name, false, "", "")});
}

status_t BQuery::PushOp(query_op op)
{
	QueryData& d = *fData;
	if (d.fetched) {
		return B_NOT_ALLOWED;
	}
	const size_t needs = op == B_NOT ? 1 : 2;
	if (d.stack.size() < needs) {
		return d.pushed = B_BAD_VALUE;
	}
	QueryData::Item right = std::move(d.stack.back());
	d.stack.pop_back();
	if (op == B_NOT) {
		if (right.value) {
			return d.pushed = B_BAD_VALUE;
		}
		return push(d, {.text = "!(" + right.text + ")"});
	}
	QueryData::Item left = std::move(d.stack.back());
	d.stack.pop_back();
	if (op == B_AND || op == B_OR) {
		if (left.value || right.value) {
			return d.pushed = B_BAD_VALUE;
		}
		return push(d,
		            {.text = "(" + left.text + (op == B_AND ? " && " : " || ") + right.text + ")"});
	}
	// An attribute and a value, as they were pushed.
	if (left.value || !right.value) {
		return d.pushed = B_BAD_VALUE;
	}
	const char* sign = nullptr;
	std::string value = right.string ? quoted(right.text, false, "", "") : right.text;
	switch (op) {
	case B_EQ:
		sign = right.folded ? "~=" : "==";
		break;
	case B_NE:
		sign = right.folded ? "!~=" : "!=";
		break;
	case B_GT:
		sign = ">";
		break;
	case B_GE:
		sign = ">=";
		break;
	case B_LT:
		sign = "<";
		break;
	case B_LE:
		sign = "<=";
		break;
	case B_CONTAINS:
	case B_BEGINS_WITH:
	case B_ENDS_WITH:
		if (!right.string) {
			return d.pushed = B_BAD_VALUE;
		}
		sign = right.folded ? "~=" : "==";
		value =
		    quoted(right.text, true, op == B_BEGINS_WITH ? "" : "*", op == B_ENDS_WITH ? "" : "*");
		break;
	default:
		return d.pushed = B_BAD_VALUE;
	}
	return push(d, {.text = "(" + left.text + " " + sign + " " + value + ")"});
}

status_t BQuery::PushUInt32(uint32 value)
{
	return number(*fData, "%lu", static_cast<unsigned long>(value));
}
status_t BQuery::PushInt32(int32 value)
{
	return number(*fData, "%ld", static_cast<long>(value));
}
status_t BQuery::PushUInt64(uint64 value)
{
	return number(*fData, "%llu", static_cast<unsigned long long>(value));
}
status_t BQuery::PushInt64(int64 value)
{
	return number(*fData, "%lld", static_cast<long long>(value));
}
status_t BQuery::PushFloat(float value)
{
	return number(*fData, "%.9g", double{value});
}
status_t BQuery::PushDouble(double value)
{
	return number(*fData, "%.17g", value);
}
status_t BQuery::PushString(const char* value, bool case_insensitive)
{
	if (value == nullptr) {
		return fData->pushed = B_BAD_VALUE;
	}
	return push(*fData, {.text = value, .value = true, .string = true, .folded = case_insensitive});
}
status_t BQuery::PushDate(const char* date)
{
	const std::string_view words = date != nullptr ? date : "";
	std::time_t seconds = 0;
	if (!parse_date(words, std::time_t(real_time_clock()), seconds)) {
		return fData->pushed = B_BAD_VALUE;
	}
	if (words.find_first_not_of("-0123456789 ") == std::string_view::npos &&
	    words.find('-', 1) == std::string_view::npos) {
		return PushInt64(int64(seconds));
	}
	// The words stay in the predicate, and are a number when it is asked: in a query that was
	// saved "yesterday" stays yesterday.
	return push(*fData, {.text = "%" + std::string(words) + "%", .value = true});
}

status_t BQuery::SetVolume(const BVolume* volume)
{
	if (fData->fetched) {
		return B_NOT_ALLOWED;
	}
	if (volume == nullptr || volume->InitCheck() != B_OK) {
		return B_BAD_VALUE;
	}
	Fid root;
	if (const status_t s = names()->volume_root(me(), uint32(volume->Device()), root); s != B_OK) {
		return s;
	}
	close(fData->directory);
	fData->directory = root;
	return B_OK;
}

status_t BQuery::SetDirectory(const BDirectory* directory)
{
	if (fData->fetched) {
		return B_NOT_ALLOWED;
	}
	node_ref ref;
	if (directory == nullptr || directory->InitCheck() != B_OK) {
		return B_BAD_VALUE;
	}
	// A fid of the query's own: the BDirectory may go before the answer is read.
	if (const status_t s = directory->GetNodeRef(&ref); s != B_OK) {
		return s;
	}
	if (ref.cap == nullptr) {
		return B_NOT_ALLOWED;
	}
	Fid own;
	if (const status_t s = redeem(ref.cap->handle(), uint32(ref.device), false, own, nullptr);
	    s != B_OK) {
		return s;
	}
	close(fData->directory);
	fData->directory = own;
	return B_OK;
}

status_t BQuery::SetPredicate(const char* expression)
{
	if (fData->fetched) {
		return B_NOT_ALLOWED;
	}
	if (expression == nullptr) {
		return B_BAD_VALUE;
	}
	fData->stack.clear();
	fData->pushed = B_OK;
	fData->predicate = expression;
	return B_OK;
}

status_t BQuery::SetTarget(BMessenger target)
{
	if (fData->fetched) {
		return B_NOT_ALLOWED;
	}
	if (!target.IsValid()) {
		return B_BAD_VALUE;
	}
	fData->target = std::move(target);
	fData->flags |= B_LIVE_QUERY;
	return B_OK;
}

status_t BQuery::SetFlags(uint32 flags)
{
	if (fData->fetched) {
		return B_NOT_ALLOWED;
	}
	if ((flags & ~(B_LIVE_QUERY | B_QUERY_SCAN)) != 0) {
		return B_BAD_VALUE;
	}
	fData->flags = flags;
	return B_OK;
}

bool BQuery::IsLive() const
{
	return (fData->flags & B_LIVE_QUERY) != 0;
}

status_t BQuery::GetPredicate(BString* predicate)
{
	if (predicate == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = build(*fData); s != B_OK) {
		return s;
	}
	predicate->SetTo(fData->predicate.c_str());
	return B_OK;
}

status_t BQuery::GetPredicate(char* buffer, size_t length)
{
	if (buffer == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = build(*fData); s != B_OK) {
		return s;
	}
	if (fData->predicate.size() + 1 > length) {
		return B_BAD_VALUE;
	}
	std::memcpy(buffer, fData->predicate.c_str(), fData->predicate.size() + 1);
	return B_OK;
}

size_t BQuery::PredicateLength()
{
	return build(*fData) == B_OK ? fData->predicate.size() + 1 : 0;
}

dev_t BQuery::TargetDevice() const
{
	return fData->directory ? dev_t(fData->directory.volume) : -1;
}

uint32 BQuery::Fault() const
{
	return fData->answer.fault;
}
uint32 BQuery::FaultPlace() const
{
	return fData->answer.place;
}

status_t BQuery::Fetch()
{
	QueryData& d = *fData;
	if (d.fetched) {
		return B_NOT_ALLOWED;
	}
	if (const status_t s = build(d); s != B_OK) {
		return s;
	}
	if (!d.directory) {
		return B_NO_INIT;
	}
	const bool live = (d.flags & B_LIVE_QUERY) != 0;
	if (live && !d.target.IsValid()) {
		return B_NO_INIT;
	}
	kaos::fs::Session* const s = session(d.directory.volume);
	if (s == nullptr) {
		return B_NO_INIT;
	}
	if (live) {
		// The ring first: a live query without one is refused.
		if (const status_t ring = BPrivate::Monitor::ring_for(d.directory.volume); ring != B_OK) {
			return ring;
		}
	}
	const uint32 flags = (live ? uint32{KAOS_FS_QUERY_LIVE} : 0) |
	                     ((d.flags & B_QUERY_SCAN) != 0 ? uint32{KAOS_FS_QUERY_SCAN} : 0);
	const std::string text = with_dates(d.predicate, std::time_t(real_time_clock()));
	status_t asked = B_OK;
	if (live) {
		BPrivate::Monitor::Held held; // the thread reads no notice of it before it is whole
		d.live = new BPrivate::Monitor::Live;
		d.live->cookie = held.new_cookie();
		d.live->volume = d.directory.volume;
		d.live->target = d.target;
		asked = s->query(me(), d.directory.number, text, flags, d.live->cookie, d.answer);
		if (asked == B_OK) {
			d.live->number = d.answer.number;
			held.add(d.live);
		} else {
			delete d.live;
			d.live = nullptr;
		}
	} else {
		asked = s->query(me(), d.directory.number, text, flags, 0, d.answer);
	}
	if (asked != B_OK) {
		return asked;
	}
	d.number = d.answer.number;
	d.fetched = true;
	d.piece.resize(kPiece);
	return B_OK;
}

status_t BQuery::GetNextRef(entry_ref* ref)
{
	QueryData& d = *fData;
	if (ref == nullptr || !d.fetched) {
		return ref == nullptr ? B_BAD_VALUE : B_FILE_ERROR;
	}
	kaos::fs::Session* const s = session(d.directory.volume);
	for (;;) {
		if (d.at >= d.size) {
			if (d.ended) {
				return B_ENTRY_NOT_FOUND;
			}
			bool last = false;
			d.at = d.size = 0;
			if (const status_t got = s->query_next(me(), d.number, d.piece, d.size, last);
			    got != B_OK) {
				return got;
			}
			if (last) {
				d.ended = true;
				if (d.live != nullptr) {
					BPrivate::Monitor::end_of_answer(d.live);
				}
			}
			if (d.size == 0) {
				if (d.ended) {
					return B_ENTRY_NOT_FOUND;
				}
				continue;
			}
		}
		kaos_fs_dirent e{};
		std::memcpy(&e, d.piece.data() + d.at, sizeof e);
		if (e.size < sizeof e + e.name_length + 16 || d.at + e.size > d.size) {
			d.at = d.size = 0;
			d.ended = true;
			return B_IO_ERROR; // the server does not hold to the protocol
		}
		const std::string name(reinterpret_cast<const char*>(d.piece.data()) + d.at + sizeof e,
		                       e.name_length);
		uint64 directory = 0, token = 0;
		std::memcpy(&directory, d.piece.data() + d.at + e.size - 16, 8);
		std::memcpy(&token, d.piece.data() + d.at + e.size - 8, 8);
		d.at += e.size;
		if (d.live != nullptr && !BPrivate::Monitor::first_time(d.live, directory, name.c_str())) {
			continue; // a notice told it already
		}
		// What opens it: the token gives a fid, and that an export for the ref.
		entry_ref made(dev_t(d.directory.volume), ino_t(directory), name.c_str());
		uint32 number = 0;
		if (names()->take_number(me(), d.directory.volume, number) == B_OK) {
			kaos_node_info info{};
			if (s->redeem_token(me(), d.number, e.ino, token, number, 0, &info) == B_OK) {
				kaos_handle_t badge = 0;
				if ((info.rights & KAOS_FS_EXPORT) != 0 &&
				    s->export_node(me(), number, info.rights & kRefRights, badge) == B_OK) {
					made.cap = new (std::nothrow) BPrivate::SharedHandle(badge);
					if (made.cap == nullptr) {
						BPrivate::close_handle(badge);
					}
				}
				close({d.directory.volume, number});
			} else {
				names()->give_number(d.directory.volume, number);
			}
		}
		*ref = std::move(made);
		return B_OK;
	}
}

status_t BQuery::GetNextEntry(BEntry* entry, bool traverse)
{
	entry_ref ref;
	if (entry == nullptr) {
		return B_BAD_VALUE;
	}
	const status_t s = GetNextRef(&ref);
	return s == B_OK ? entry->SetTo(&ref, traverse) : s;
}

status_t BQuery::Rewind()
{
	return B_NOT_SUPPORTED;
}
int32 BQuery::CountEntries()
{
	return B_NOT_SUPPORTED;
}
