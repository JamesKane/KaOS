// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kit's one reader of notices (LLD-06.6 §4.2): the targets, their watches, the live queries,
// and the thread that makes messages.
#pragma once

#include "storage.hpp"

#include <Messenger.h>
#include <Node.h>
#include <set>
#include <string>
#include <utility>

namespace BPrivate::Monitor {

// A live query's part, which the thread and the BQuery both use, under the hub's lock.
struct Live {
	uint64 cookie = 0;
	uint32 volume = 0;
	uint64 number = 0; // the server's, for a token
	BMessenger target;
	// While the first answer is still read an entry can come twice, once by each way; the
	// second is left out. (directory, name) of what was given.
	bool reading = true;
	std::set<std::pair<uint64, std::string>> given;
};

status_t watch(const node_ref& node, uint32 flags, const BMessenger& target);
status_t stop_one(const node_ref& node, const BMessenger& target);
status_t watch_mounts(dev_t volume, const BMessenger& target);
status_t stop(const BMessenger& target);

// A session's ring is opened, and the thread reads it from now on.
status_t ring_for(uint32 volume);
// A live query is asked with the hub held, so that its first notice finds it whole: a cookie,
// then the query in the table, then the server's number in it.
class Held
{
  public:
	Held();
	~Held();
	Held(const Held&) = delete;
	Held& operator=(const Held&) = delete;
	uint64 new_cookie();
	void add(Live* live);
};
void remove(Live* live);
// For BQuery, while it reads: true if the entry was not given before; it counts as given now.
bool first_time(Live* live, uint64 directory, const char* name);
void end_of_answer(Live* live);

} // namespace BPrivate::Monitor
