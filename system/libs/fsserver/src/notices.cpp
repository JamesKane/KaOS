// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Notices in a file system server (LLD-06.6 §4.1): watches of nodes, the sessions' rings, and
// the updates of live queries (LLD-06.5 §4.7). A change is told at its time, by the call that
// made it; nothing here waits for a reader.
#include "internal.hpp"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace kaos::fsserver {

namespace {
constexpr uint64_t kStatEvery = 100'000'000;  // ns, for each node and watch
constexpr uint64_t kStatLate = 2'000'000'000; // a file that is being written, for those who
                                              // did not ask for more
constexpr size_t kLiveNodes = 16384; // changed in one transaction: more, and the queries ask again
constexpr uint32_t kLiveStep = 256;  // nodes that are judged before other work has its turn
constexpr uint64_t kLiveCall = ~uint64_t{0}; // whose misses these are
} // namespace

Core::~Core()
{
	volume_.observer = nullptr;
}

void Core::make_notices()
{
	notices_ = std::make_unique<Notices>();
}

bool Core::notices_open(uint64_t badge, std::byte* mine, size_t mine_size, const std::byte* peer,
                        size_t peer_size, size_t slots)
{
	uint32_t session = 0;
	return session_of(badge, session) != nullptr &&
	       notices_->rings[session].open(mine, mine_size, peer, peer_size, slots);
}

void Core::notices_close(uint64_t badge)
{
	uint32_t session = 0;
	if (session_of(badge, session) != nullptr) {
		end_notices(session);
	}
}

// The session's ring is no more: its watches and its live queries end with it.
void Core::end_notices(uint32_t session)
{
	Notices& n = *notices_;
	n.rings[session].close();
	std::erase_if(n.watches, [&](const auto& w) { return w.second.session == session; });
	std::erase_if(n.stats, [&](const auto& s) { return std::get<1>(s.first) == session; });
	std::erase(n.bells, session);
	n.counts[session] = 0;
	std::erase_if(queries_, [&](const auto& q) {
		const bool goes = q->session == session && q->live;
		n.live -= goes ? 1 : 0;
		return goes;
	});
	live_drop();
}

uint32_t Core::watches() const
{
	return uint32_t(notices_->watches.size());
}

std::vector<uint64_t> Core::take_bells()
{
	std::vector<uint64_t> out;
	for (const uint32_t session : notices_->bells) {
		out.push_back(kSessionBadge | uint64_t{sessions_[session].state >> 16} << 16 | session);
	}
	notices_->bells.clear();
	return out;
}

void Core::put(uint32_t session, const kaos_fs_notice& notice, std::string_view name)
{
	Notices& n = *notices_;
	kaos_fs_notice with = notice;
	with.volume = volume_id_;
	with.txn = volume_.open_txn();
	if (n.rings[session].put(with, name, volume_id_) &&
	    std::find(n.bells.begin(), n.bells.end(), session) == n.bells.end()) {
		n.bells.push_back(session);
	}
}

// WATCH. 0: fid, flags; 1: a cookie. The watch is the node's: the fid may be closed.
Step Core::watch(uint32_t session, const Request& r)
{
	Notices& n = *notices_;
	const Fid* f = fid(session, low(r.word(0)));
	if (f == nullptr || f->ino == kDead) {
		return Step::fail(f == nullptr ? kFileError : kEntryNotFound);
	}
	const uint32_t flags = high(r.word(0));
	if ((f->rights & KAOS_FS_WATCH) == 0) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	if (flags == 0 || (flags & ~uint32_t{KAOS_FS_WATCH_FLAGS}) != 0 ||
	    !n.rings[session].is_open()) {
		return refuse(KAOS_FS_BAD_REQUEST); // NOTICES comes first
	}
	const auto [from, to] = n.watches.equal_range(f->ino);
	for (auto it = from; it != to; ++it) {
		if (it->second.session == session && it->second.cookie == r.word(1)) {
			it->second.flags = flags;
			return {};
		}
	}
	if (n.counts[session] >= KAOS_FS_WATCHES_PER_SESSION || n.watches.size() >= KAOS_FS_WATCHES) {
		return Step::fail(kNoMemory);
	}
	n.watches.insert({f->ino, {.session = session, .flags = flags, .cookie = r.word(1)}});
	n.counts[session]++;
	return {};
}

// UNWATCH. 0: cookie; 1: ino, or 0 for all with this cookie. The answer: how many ended.
Step Core::unwatch(uint32_t session, const Request& r, Answer& a)
{
	Notices& n = *notices_;
	const uint64_t cookie = r.word(0);
	const Ino node = r.word(1);
	const size_t ended = std::erase_if(n.watches, [&](const auto& w) {
		return w.second.session == session && w.second.cookie == cookie &&
		       (node == 0 || w.first == node);
	});
	std::erase_if(n.stats, [&](const auto& s) {
		return std::get<1>(s.first) == session && std::get<2>(s.first) == cookie &&
		       (node == 0 || std::get<0>(s.first) == node);
	});
	n.counts[session] -= uint32_t(ended);
	a.words[0] = ended;
	a.count = 1;
	return {};
}

// ---- What an operation tells (§4.1's table) ----

// An entry was made (CREATED), is no more (REMOVED) or has moved to (`to`, `name`).
void Core::note_entry(uint8_t opcode, Ino directory, std::string_view name, Ino node, Ino to)
{
	Notices& n = *notices_;
	if (n.watches.empty()) {
		return;
	}
	kaos_fs_notice notice{};
	notice.opcode = opcode;
	notice.ino = node;
	notice.directory = directory;
	notice.to = to;
	std::vector<std::pair<uint32_t, uint64_t>> told; // a session's cookie hears of it once
	const auto tell = [&](Ino watched, uint32_t flag) {
		const auto [from, end] = n.watches.equal_range(watched);
		for (auto it = from; it != end; ++it) {
			const std::pair<uint32_t, uint64_t> who{it->second.session, it->second.cookie};
			if ((it->second.flags & flag) != 0 &&
			    std::find(told.begin(), told.end(), who) == told.end()) {
				told.push_back(who);
				notice.cookie = who.second;
				put(who.first, notice, name);
			}
		}
	};
	tell(directory, KAOS_FS_WATCH_DIRECTORY);
	if (opcode == KAOS_FS_NOTE_MOVED) {
		tell(to, KAOS_FS_WATCH_DIRECTORY);
	}
	if (opcode != KAOS_FS_NOTE_CREATED) {
		tell(node, KAOS_FS_WATCH_NAME);
	}
}

// A new entry: nothing had it before.
void Core::made_entry(Ino directory, std::string_view name, Ino node)
{
	note_entry(KAOS_FS_NOTE_CREATED, directory, name, node);
	live_new(node);
}

// The node has no name any more: its watches end, after they have heard of it.
void Core::note_gone(Ino node)
{
	Notices& n = *notices_;
	if (n.watches.empty() || n.watches.find(node) == n.watches.end()) {
		return;
	}
	kaos_node_info info{};
	if (const Step s = volume_.stat(node, info); s.miss() || (s.done() && info.links != 0)) {
		return;
	}
	const auto [from, to] = n.watches.equal_range(node);
	for (auto it = from; it != to; ++it) {
		n.counts[it->second.session]--;
	}
	n.watches.erase(node);
	std::erase_if(n.stats, [&](const auto& s) { return std::get<0>(s.first) == node; });
}

void Core::note_stat(Ino node, uint32_t fields, bool writing)
{
	Notices& n = *notices_;
	if (n.watches.empty()) {
		return;
	}
	const auto tell = [&](Ino watched, uint32_t flag) {
		const auto [from, to] = n.watches.equal_range(watched);
		for (auto it = from; it != to; ++it) {
			const Notices::Watch& w = it->second;
			if ((w.flags & flag) == 0) {
				continue;
			}
			Notices::Stat& st = n.stats[{node, w.session, w.cookie}];
			const bool interim = (w.flags & KAOS_FS_WATCH_INTERIM_STAT) != 0;
			if (writing && !interim) {
				// Told when the writer closes, or after two seconds.
				st.fields |= fields;
				st.due = st.due != 0 ? st.due : n.now + kStatLate;
				continue;
			}
			const uint32_t all = fields | (writing ? uint32_t{KAOS_FS_STAT_INTERIM_UPDATE} : 0);
#if !defined(KAOS_NOTICE_FLAW_EACH_STAT)
			if (st.last != 0 && n.now - st.last < kStatEvery) {
				st.fields |= all; // the timer tells the last one
				st.due =
				    st.due != 0 && st.due < st.last + kStatEvery ? st.due : st.last + kStatEvery;
				continue;
			}
#endif
			kaos_fs_notice notice{};
			notice.opcode = KAOS_FS_NOTE_STAT;
			notice.ino = node;
			notice.fields = all | st.fields;
			notice.cookie = w.cookie;
			put(w.session, notice, {});
			st = {.last = n.now, .due = 0, .fields = 0};
		}
	};
	tell(node, KAOS_FS_WATCH_STAT);
	// CHILDREN: a directory's watch hears of what is in it, found through the one parent.
	Ino directory = 0;
	std::string name;
	if (volume_.name_of(node, directory, name).done() && directory != 0) {
		tell(directory, KAOS_FS_WATCH_CHILDREN);
	}
}

void Core::note_attr(Ino node, std::string_view attribute, uint32_t cause, uint32_t type)
{
	Notices& n = *notices_;
	if (n.watches.empty()) {
		return;
	}
	kaos_fs_notice notice{};
	notice.opcode = KAOS_FS_NOTE_ATTR;
	notice.ino = node;
	notice.fields = cause;
	notice.type = type;
	const auto tell = [&](Ino watched, uint32_t flag) {
		const auto [from, to] = n.watches.equal_range(watched);
		for (auto it = from; it != to; ++it) {
			if ((it->second.flags & flag) != 0) {
				notice.cookie = it->second.cookie;
				put(it->second.session, notice, attribute);
			}
		}
	};
	tell(node, KAOS_FS_WATCH_ATTR);
	Ino directory = 0;
	std::string name;
	if (volume_.name_of(node, directory, name).done() && directory != 0) {
		tell(directory, KAOS_FS_WATCH_CHILDREN);
	}
	note_stat(node, KAOS_FS_STAT_CHANGE_TIME, false);
}

// Is there an attribute of that name? For the cause that a write's notice tells.
Step Core::attr_there(Ino node, std::string_view name, bool& there)
{
	there = false;
	if (notices_->watches.empty()) {
		return {};
	}
	uint32_t type = 0;
	uint64_t size = 0;
	const Step s = volume_.attr_info(node, name, type, size);
	there = s.done();
	return s.miss() ? s : Step{};
}

void Core::send_stats(Ino only, uint64_t until)
{
	Notices& n = *notices_;
	for (auto& [key, st] : n.stats) {
		const auto& [node, session, cookie] = key;
		if (st.due == 0 || (only != 0 && node != only) || (only == 0 && st.due > until)) {
			continue;
		}
		kaos_fs_notice notice{};
		notice.opcode = KAOS_FS_NOTE_STAT;
		notice.ino = node;
		notice.fields = st.fields;
		notice.cookie = cookie;
		put(session, notice, {});
		st = {.last = n.now, .due = 0, .fields = 0};
	}
}

// A fid that could write was closed: those who wait for the file's stat hear of it now.
void Core::note_closed(Ino node)
{
	if (!notices_->stats.empty()) {
		send_stats(node, 0);
	}
}

void Core::tick(uint64_t now)
{
	Notices& n = *notices_;
	n.now = now;
	if (n.live != 0) {
		live_send();
	}
	if (!n.stats.empty()) {
		send_stats(0, now);
		std::erase_if(n.stats, [&](const auto& s) {
			return s.second.due == 0 && s.second.last + kStatEvery <= now;
		});
	}
	// A ring that was full and has room again.
	for (uint32_t session = 0; session < n.rings.size(); session++) {
		if (n.rings[session].overflowed() && n.rings[session].resume(volume_id_) &&
		    std::find(n.bells.begin(), n.bells.end(), session) == n.bells.end()) {
			n.bells.push_back(session);
		}
	}
}

uint64_t Core::next_tick() const
{
	const Notices& n = *notices_;
	if (!n.waits && n.closed_txn <= volume_.durable_txn() &&
	    (!n.closed.nodes.empty() || !n.closed.after.empty() || !n.held.empty())) {
		return n.now + 1; // more of the last transaction's changes are to be judged
	}
	uint64_t next = 0;
	for (const auto& [key, st] : n.stats) {
		next = st.due != 0 && (next == 0 || st.due < next) ? st.due : next;
	}
	return next;
}

// ---- Live queries (LLD-06.5 §4.7) ----

bool Core::notices_ready(uint32_t session) const
{
	return notices_->rings[session].is_open();
}

void Core::live_count(int by)
{
	Notices& n = *notices_;
	const bool was = n.live != 0;
	n.live = uint32_t(int(n.live) + by);
	if (!was && n.live != 0) {
		n.open_txn = volume_.open_txn();
		volume_.live(true);
	}
	live_drop();
}

// Nobody is left to be told.
void Core::live_drop()
{
	Notices& n = *notices_;
	if (n.live == 0) {
		n.open = n.closed = {};
		n.held.clear();
		n.waits = false;
		volume_.live(false);
	}
}

// Does the query's answer have the entry now? What is not beneath is not evaluated.
Step Core::live_judge(const Query& q, Ino node, Ino directory, const std::string& name, bool& yes)
{
	yes = false;
	uint8_t type = 0;
	beneath_memory_.clear(); // it is one query's, for one step
	return query_judge(q, 0, node, directory, name, yes, type);
}

Step Core::live_names(Ino node, Entries& out)
{
	uint64_t cookie[2] = {0, 0};
	for (;;) {
		Ino directory = 0;
		std::string name;
		bool more = false;
		if (const Step s = volume_.names_of(node, cookie, directory, name, more); !s.done()) {
			return s;
		}
		if (directory == 0) {
			return {};
		}
		out.emplace_back(directory, std::move(name));
		if (!more) {
			return {};
		}
	}
}

// Has the open transaction closed since the last look? Then what was noted belongs to it.
void Core::live_roll()
{
	Notices& n = *notices_;
	const uint64_t txn = volume_.open_txn();
#if !defined(KAOS_QUERY_FLAW_LIVE_EARLY) // the control: told before the commit
	if (txn == n.open_txn && txn != 0) { // 0: a volume without transactions
		return;
	}
#endif
	if (n.open.nodes.empty() && n.open.after.empty()) {
		n.open_txn = txn;
		n.open.lost = 0;
		return;
	}
	// A transaction closes only when the one before it is durable.
	for (const Notices::Later& l : n.held) {
		if (Query* const q = live_query(l.query); q != nullptr) {
			put(q->session, l.notice, l.name);
		}
	}
	n.held.clear();
	// What is left there has not changed since, so it is not in the other.
	n.closed.nodes.merge(n.open.nodes);
	std::move(n.open.after.begin(), n.open.after.end(), std::back_inserter(n.closed.after));
	n.open = {};
	n.closed_txn = n.open_txn;
	n.open_txn = txn;
	n.waits = false;
}

Core::Query* Core::live_query(uint64_t id)
{
	for (const auto& q : queries_) {
		if (q->id == id && q->live) {
			return q.get();
		}
	}
	return nullptr;
}

// Before a change of a node, of its names or of its attributes: what does each live query have of
// it? At its first change in a transaction that is the state of the last commit; a query that has
// not read its first answer to the end may have seen each state between, so it is asked each time.
Step Core::live_before(Ino node)
{
	Notices& n = *notices_;
	if (n.live == 0) {
		return {};
	}
	live_roll();
	const auto has_id = [](const std::vector<uint64_t>& ids, uint64_t id) {
		return std::find(ids.begin(), ids.end(), id) != ids.end();
	};
	const auto old = n.closed.nodes.find(node);
	const auto mine = n.open.nodes.find(node);
	std::vector<const Query*> asked;
	for (const auto& q : queries_) {
		const bool settled = q->id <= n.open.lost ||
		                     (mine != n.open.nodes.end() && has_id(mine->second.known, q->id) &&
		                      !has_id(mine->second.loose, q->id));
		if (q->live && (old != n.closed.nodes.end() || !settled)) {
			asked.push_back(q.get());
		}
	}
	if (asked.empty()) {
		return {};
	}
	Entries names;
	if (const Step s = live_names(node, names); s.miss()) {
		return s;
	}
	std::vector<std::pair<uint64_t, Entries>> has;
	for (const Query* const q : asked) {
		Entries& of = has.emplace_back(q->id, Entries{}).second;
		for (const auto& [directory, name] : names) {
			bool yes = false;
			if (const Step s = live_judge(*q, node, directory, name, yes); s.miss()) {
				return s;
			}
			if (yes) {
				of.emplace_back(directory, name);
			}
		}
	}
	// All of it is known, and nothing below asks the volume.
	if (old != n.closed.nodes.end()) {
		live_tell(node, old->second, has);
		n.closed.nodes.erase(old);
	}
	if (mine == n.open.nodes.end() && n.open.nodes.size() >= kLiveNodes) {
		for (const auto& q : queries_) {
			if (q->live && q->id > n.open.lost) {
				kaos_fs_notice notice{};
				notice.opcode = KAOS_FS_NOTE_OVERFLOW;
				notice.kind = KAOS_FS_NOTE_QUERY;
				notice.cookie = q->cookie;
				n.open.after.push_back({.query = q->id, .notice = notice, .name = {}});
			}
		}
		n.open.nodes.clear();
		n.open.lost = query_serial_;
		return {};
	}
	Changed& c = n.open.nodes[node];
	for (const Query* const q : asked) {
		if (q->id <= n.open.lost) {
			continue;
		}
		const auto& of = std::find_if(has.begin(), has.end(), [&](const auto& h) {
			                 return h.first == q->id;
		                 })->second;
		const bool again = has_id(c.known, q->id);
		if (again && !has_id(c.loose, q->id)) {
			continue; // it was asked for the other transaction's sake
		}
		for (const auto& [directory, name] : of) {
			const bool there = std::any_of(c.was.begin(), c.was.end(), [&](const Changed::Was& w) {
				return w.query == q->id && w.directory == directory && w.name == name;
			});
			if (!there) {
				c.was.push_back({.query = q->id, .directory = directory, .name = name});
			}
		}
		if (!again) {
			c.known.push_back(q->id);
			if (!q->end) {
				c.loose.push_back(q->id);
			}
		}
	}
	return {};
}

// A node that was not there: no query had it.
void Core::live_new(Ino node)
{
	Notices& n = *notices_;
	if (n.live == 0) {
		return;
	}
	live_roll();
	if (n.open.nodes.size() >= kLiveNodes) {
		(void)live_before(node); // it says so, or asks
		return;
	}
	Changed& c = n.open.nodes[node];
	for (const auto& q : queries_) {
		if (q->live && q->id > n.open.lost) {
			c.known.push_back(q->id);
			if (!q->end) {
				c.loose.push_back(q->id);
			}
		}
	}
}

// What a transaction changed for the queries that knew of the node: CREATED for what one has now
// and had not, REMOVED for what it had and has not.
void Core::live_tell(Ino node, const Changed& c,
                     const std::vector<std::pair<uint64_t, Entries>>& has)
{
	Notices& n = *notices_;
	for (const uint64_t id : c.known) {
		const Query* const q = live_query(id);
		const auto now =
		    std::find_if(has.begin(), has.end(), [&](const auto& h) { return h.first == id; });
		if (q == nullptr || now == has.end()) {
			continue;
		}
		kaos_fs_notice notice{};
		notice.kind = KAOS_FS_NOTE_QUERY;
		notice.ino = node;
		notice.cookie = q->cookie;
		for (const Changed::Was& w : c.was) {
			if (w.query == id && std::find(now->second.begin(), now->second.end(),
			                               std::pair(w.directory, w.name)) == now->second.end()) {
				notice.opcode = KAOS_FS_NOTE_REMOVED;
				notice.directory = w.directory;
				n.held.push_back({.query = id, .notice = notice, .name = w.name});
			}
		}
		// A program that had not read to the end is told in any case: the entry may have moved
		// over the place where it reads (§4.7).
#if defined(KAOS_QUERY_FLAW_LIVE_ONLY_NEW)
		const bool any = false;
#else
		const bool any = std::find(c.loose.begin(), c.loose.end(), id) != c.loose.end();
#endif
		for (const auto& [directory, name] : now->second) {
			const bool had = std::any_of(c.was.begin(), c.was.end(), [&](const Changed::Was& w) {
				return w.query == id && w.directory == directory && w.name == name;
			});
			if (!had || any) {
				notice.opcode = KAOS_FS_NOTE_CREATED;
				notice.directory = directory;
				notice.to = token(*q, node);
				n.held.push_back({.query = id, .notice = notice, .name = name});
				notice.to = 0;
			}
		}
	}
}

// The next nodes of the closed transaction. They have not changed since: what a query has of them
// now is what it had at the commit.
Step Core::live_step(bool& more)
{
	Notices& n = *notices_;
	for (uint32_t i = 0; i < kLiveStep && !n.closed.nodes.empty(); i++) {
		const auto it = n.closed.nodes.begin();
		Entries names;
		if (const Step s = live_names(it->first, names); s.miss()) {
			return s; // another status: it has no name any more
		}
		std::vector<std::pair<uint64_t, Entries>> has;
		for (const uint64_t id : it->second.known) {
			const Query* const q = live_query(id);
			if (q == nullptr) {
				continue;
			}
			Entries& of = has.emplace_back(id, Entries{}).second;
			for (const auto& [directory, name] : names) {
				bool yes = false;
				if (const Step s = live_judge(*q, it->first, directory, name, yes); s.miss()) {
					return s;
				}
				if (yes) {
					of.emplace_back(directory, name);
				}
			}
		}
		live_tell(it->first, it->second, has);
		n.closed.nodes.erase(it);
	}
	more = !n.closed.nodes.empty();
	return {};
}

// After a commit: what it changed is sent, a piece at a time.
void Core::live_send()
{
	Notices& n = *notices_;
	live_roll();
#if !defined(KAOS_QUERY_FLAW_LIVE_EARLY)
	if (n.closed_txn > volume_.durable_txn()) {
		return;
	}
#endif
	bool more = false;
	for (;;) {
		const bool parks = volume_.begin(kLiveCall);
		const Step s = live_step(more);
		volume_.end(kLiveCall, !s.miss());
		n.waits = s.miss();
		if (!s.miss() || parks) {
			break;
		}
		volume_.pump();
	}
	if (!n.waits && !more) {
		std::move(n.closed.after.begin(), n.closed.after.end(), std::back_inserter(n.held));
		n.closed.after.clear();
	}
	for (const Notices::Later& l : n.held) {
		if (const Query* const q = live_query(l.query); q != nullptr) {
			put(q->session, l.notice, l.name);
		}
	}
	n.held.clear();
}

// A directory that moves takes all below it along, and none of that is changed itself: a query
// for which it changes sides is told to ask again.
Step Core::live_edge_before(Edges& edges, Ino node, Ino from)
{
	for (const auto& q : queries_) {
		bool below = false;
		if (!q->live) {
			continue;
		}
		// The query's own directory, or one above it: all of the query goes along.
		bool carried = false;
		if (const Step s = beneath(q->directory, node, carried); s.miss()) {
			return s;
		}
		if (carried) {
			continue;
		}
		if (const Step s = beneath(from, q->directory, below); s.miss()) {
			return s;
		}
		edges.emplace_back(q->id, below);
	}
	return {};
}

void Core::live_edge_after(const Edges& edges, Ino to)
{
	for (const auto& [id, was] : edges) {
		const Query* const q = live_query(id);
		bool below = false;
		if (q != nullptr && (!beneath(to, q->directory, below).done() || below != was)) {
			kaos_fs_notice notice{};
			notice.opcode = KAOS_FS_NOTE_OVERFLOW;
			notice.kind = KAOS_FS_NOTE_QUERY;
			notice.cookie = q->cookie;
			notices_->open.after.push_back({.query = id, .notice = notice, .name = {}});
		}
	}
}

// A directory is no more: a live query of it has ended.
void Core::live_removed(Ino node)
{
	for (const auto& q : queries_) {
		if (q->live && q->directory == node) {
			kaos_fs_notice notice{};
			notice.opcode = KAOS_FS_NOTE_QUERY_END;
			notice.kind = KAOS_FS_NOTE_QUERY;
			notice.cookie = q->cookie;
			notice.ino = node;
			notices_->open.after.push_back({.query = q->id, .notice = notice, .name = {}});
		}
	}
}

// What a mapping has stored: the commit found it, and gives the file its new time.
Step Core::storing(Ino node, const std::function<Step()>& change)
{
	if (const Step s = live_before(node); s.miss()) {
		return s;
	}
	const Step s = change();
#if !defined(KAOS_NOTICE_FLAW_MAPPED_SILENT)
	if (s.done()) {
		note_stat(node, KAOS_FS_STAT_MODIFICATION_TIME | KAOS_FS_STAT_CHANGE_TIME, false);
	}
#endif
	return s;
}

} // namespace kaos::fsserver
