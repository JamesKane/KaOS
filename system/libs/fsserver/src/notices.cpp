// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Notices in a file system server (LLD-06.6 §4.1): watches of nodes, the sessions' rings, and
// the updates of live queries (LLD-06.5 §4.7). A change is told at its time, by the call that
// made it; nothing here waits for a reader.
#include "internal.hpp"

#include <algorithm>
#include <cstring>

namespace kaos::fsserver {

namespace {
constexpr uint64_t kStatEvery = 100'000'000;  // ns, for each node and watch
constexpr uint64_t kStatLate = 2'000'000'000; // a file that is being written, for those who
                                              // did not ask for more
} // namespace

Core::~Core() = default;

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
	Live nothing;
	live_after(nothing, directory, name, node);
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
	uint64_t next = 0;
	for (const auto& [key, st] : notices_->stats) {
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
	notices_->live = uint32_t(int(notices_->live) + by);
}

// Does the query's answer have the entry now? What is not beneath is not evaluated.
Step Core::live_judge(const Query& q, Ino node, Ino directory, const std::string& name, bool& yes)
{
	yes = false;
	bool below = false;
	if (const Step s = beneath(directory, q.directory, below); !s.done()) {
		return s.miss() ? s : Step{};
	}
	uint8_t type = 0;
	return below ? query_judge(q, 0, node, directory, name, yes, type) : Step{};
}

Step Core::live_names(Ino node, std::vector<std::pair<Ino, std::string>>& out)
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

// Before a change of the node itself: what each live query has of it, under each of its names.
Step Core::live_before(Live& l, Ino node)
{
	if (notices_->live == 0) {
		return {};
	}
	std::vector<std::pair<Ino, std::string>> names;
	if (const Step s = live_names(node, names); !s.done()) {
		return s;
	}
	for (const auto& [directory, name] : names) {
		if (const Step s = live_before(l, directory, name, node); !s.done()) {
			return s;
		}
	}
	return {};
}

// Before a change of one entry.
Step Core::live_before(Live& l, Ino directory, std::string_view name, Ino node)
{
	if (notices_->live == 0) {
		return {};
	}
	const std::string text(name);
	for (const auto& q : queries_) {
		bool yes = false;
		if (!q->live) {
			continue;
		}
		if (const Step s = live_judge(*q, node, directory, text, yes); !s.done()) {
			return s;
		}
		if (yes) {
			l.was.push_back({q->id, directory, text});
		}
	}
	return {};
}

// After the change: the node's entries are `now`. CREATED for what a query has now and had not,
// REMOVED for what it had and has not.
void Core::live_after(Live& l, Ino node, const std::vector<std::pair<Ino, std::string>>& now)
{
	if (notices_->live == 0) {
		return;
	}
	kaos_fs_notice notice{};
	notice.kind = KAOS_FS_NOTE_QUERY;
	notice.ino = node;
	for (const auto& q : queries_) {
		if (!q->live) {
			continue;
		}
		notice.cookie = q->cookie;
		const auto had = [&](Ino directory, const std::string& name) {
			return std::any_of(l.was.begin(), l.was.end(), [&](const Live::Was& w) {
				return w.query == q->id && w.directory == directory && w.name == name;
			});
		};
		std::vector<const std::pair<Ino, std::string>*> has;
		bool unknown = false;
		for (const auto& entry : now) {
			bool yes = false;
			if (!live_judge(*q, node, entry.first, entry.second, yes).done()) {
				unknown = true; // the change is made, and cannot be asked again
			}
			if (yes) {
				has.push_back(&entry);
			}
		}
		if (unknown) {
			notice.opcode = KAOS_FS_NOTE_OVERFLOW;
			notice.directory = notice.to = 0;
			put(q->session, notice, {});
			continue;
		}
		for (const Live::Was& w : l.was) {
			const bool still = std::any_of(has.begin(), has.end(), [&](const auto* e) {
				return e->first == w.directory && e->second == w.name;
			});
			if (w.query == q->id && !still) {
				notice.opcode = KAOS_FS_NOTE_REMOVED;
				notice.directory = w.directory;
				notice.to = 0;
				put(q->session, notice, w.name);
			}
		}
		for (const auto* e : has) {
			// A program that has not read to the end yet is told in any case: the entry may
			// have moved over the place where it reads (§4.7).
#if defined(KAOS_QUERY_FLAW_LIVE_ONLY_NEW)
			const bool tell = !had(e->first, e->second);
#else
			const bool tell = !had(e->first, e->second) || !q->end;
#endif
			if (tell) {
				notice.opcode = KAOS_FS_NOTE_CREATED;
				notice.directory = e->first;
				notice.to = token(*q, node);
				put(q->session, notice, e->second);
			}
		}
	}
}

void Core::live_after(Live& l, Ino node)
{
	if (notices_->live == 0) {
		return;
	}
	std::vector<std::pair<Ino, std::string>> names;
	if (!live_names(node, names).done()) {
		names.clear(); // told as removed; a new query has it right
	}
	live_after(l, node, names);
}

void Core::live_after(Live& l, Ino directory, std::string_view name, Ino node)
{
	live_after(l, node, {{directory, std::string(name)}});
}

// A directory that moves takes all below it along, and none of that is changed itself: a query
// for which it changes sides is told to ask again.
Step Core::live_edge_before(Live& l, Ino node, Ino from)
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
		l.below.emplace_back(q->id, below);
	}
	return {};
}

void Core::live_edge_after(const Live& l, Ino to)
{
	for (const auto& q : queries_) {
		for (const auto& [id, was] : l.below) {
			bool below = false;
			if (id != q->id || !q->live) {
				continue;
			}
			if (!beneath(to, q->directory, below).done() || below != was) {
				kaos_fs_notice notice{};
				notice.opcode = KAOS_FS_NOTE_OVERFLOW;
				notice.kind = KAOS_FS_NOTE_QUERY;
				notice.cookie = q->cookie;
				put(q->session, notice, {});
			}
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
			put(q->session, notice, {});
		}
	}
}

} // namespace kaos::fsserver
