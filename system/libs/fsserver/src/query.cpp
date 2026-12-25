// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Indexes and queries over a Volume (LLD-06.5 §3, §4.5, §4.6). The text and its meaning are
// lib/query's; here are the calls, the walk over an index or over all nodes, the floor, and the
// tokens. A step works on copies and keeps them only when it is done, so a Miss costs nothing.
#include "internal.hpp"

#include <cstring>
#include <kaos/bootfs/blake3.hpp>
#include <kaos/fsserver/core.hpp>

namespace kaos::fsserver {

namespace {

constexpr uint32_t kQueriesOfSession = 32, kQueriesOfServer = 256, kLiveOfServer = 64;
constexpr uint32_t kStep = 256;    // candidates, and then other work has its turn
constexpr uint32_t kKeys = 4096;   // of an index, most of them only looked at
constexpr uint32_t kMemory = 1024; // directories whose side of the floor is remembered
constexpr size_t kAttributeMost = size_t{64} * 1024;

// One node under one of its names, as a predicate asks about it.
class NodeEntry final : public query::Entry
{
  public:
	NodeEntry(Volume& volume, Ino node, std::string_view name)
	    : volume_(volume), node_(node), name_(name)
	{
	}
	std::string_view name() override { return name_; }
	Got stat(query::u64& size, query::i64& modified, query::i64& created) override
	{
		if (!stat_known_) {
			const Step s = volume_.stat(node_, info_);
			if (s.miss()) {
				return Miss;
			}
			stat_known_ = true;
			stat_there_ = s.done();
		}
		size = info_.size;
		modified = info_.modified;
		created = info_.created;
		return stat_there_ ? Have : Absent;
	}
	Got attribute(std::string_view name, query::u32& type, std::string& value) override
	{
		for (const Kept& k : kept_) {
			if (k.name == name) {
				type = k.type;
				value = k.value;
				return k.there ? Have : Absent;
			}
		}
		Kept k;
		k.name = name;
		uint64_t size = 0;
		uint32_t count = 0;
		Step s = volume_.attr_info(node_, name, k.type, size);
		if (s.done() && size <= kAttributeMost) {
			k.value.resize(size);
			s = volume_.attr_read(node_, name, 0,
			                      {reinterpret_cast<uint8_t*>(k.value.data()), k.value.size()},
			                      k.type, size, count);
			k.value.resize(s.done() ? count : 0);
			k.there = s.done();
		}
		if (s.miss()) {
			return Miss;
		}
		kept_.push_back(k);
		type = k.type;
		value = k.value;
		return k.there ? Have : Absent;
	}
	const kaos_node_info& info() const { return info_; }

  private:
	struct Kept {
		std::string name, value;
		uint32_t type = 0;
		bool there = false;
	};
	Volume& volume_;
	Ino node_;
	std::string name_;
	kaos_node_info info_{};
	bool stat_known_ = false, stat_there_ = false;
	std::vector<Kept> kept_;
};

class VolumeIndexes final : public query::Indexes
{
  public:
	explicit VolumeIndexes(Volume& volume) : volume_(volume) {}
	bool index(std::string_view name, query::u32& type, bool& ready) override
	{
		return volume_.index_info(name, type, ready);
	}

  private:
	Volume& volume_;
};

uint64_t ino_of(const std::string& key)
{
	uint64_t ino = 0;
	for (size_t i = key.size() - 8; i < key.size(); i++) {
		ino = ino << 8 | uint8_t(key[i]);
	}
	return ino;
}

} // namespace

void Core::set_secret(std::span<const uint8_t> secret)
{
	// A key of the tokens' own: what was given may have other uses.
	uint8_t key[32]{};
	std::memcpy(key, secret.data(), std::min(secret.size(), sizeof key));
	bootfs::Blake3 hash(key);
	static constexpr char kUse[] = "KaOS query tokens";
	hash.update({reinterpret_cast<const uint8_t*>(kUse), sizeof kUse});
	hash.finish(secret_);
}

// 64 bits that only this server can make for (query, node): a client cannot make one up for a
// node that it did not get, and the server need not remember what it returned (§3.2).
uint64_t Core::token(const Query& q, Ino node) const
{
	bootfs::Blake3 hash(secret_);
	const uint64_t words[2] = {q.id, node};
	hash.update({reinterpret_cast<const uint8_t*>(words), sizeof words});
	uint8_t digest[bootfs::Blake3::kOut];
	hash.finish(digest);
	uint64_t out = 0;
	std::memcpy(&out, digest, sizeof out);
	return out != 0 ? out : 1; // 0 is no token
}

Core::Query* Core::query_of(uint32_t session, uint64_t number)
{
	for (const auto& q : queries_) {
		if (q->session == session && q->number == number) {
			return q.get();
		}
	}
	return nullptr;
}

void Core::end_queries(uint32_t session)
{
	std::erase_if(queries_, [&](const auto& q) { return q->session == session; });
}

Step Core::index_call(uint32_t session, const Request& r, Answer& a)
{
	if (r.tag == KAOS_FS_INDEX_LIST) {
		IndexEntry e;
		const Step s = volume_.index_list(r.word(0), e);
		if (!s.done()) {
			return s;
		}
		a.words[0] = e.name.empty() ? 0 : e.next;
		a.words[1] = uint64_t{e.state} << 32 | e.type;
		a.words[2] = e.entries;
		a.words[3] = e.built;
		a.count = 4;
		append(a.bytes, std::string_view(e.name));
		return {};
	}
	const Fid* f = fid(session, low(r.word(0)));
	if (f == nullptr || f->ino == kDead) {
		return Step::fail(f == nullptr ? kFileError : kEntryNotFound);
	}
	if ((f->rights & KAOS_FS_MANAGE) == 0) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	const std::string_view name = chars(r.text);
	if (r.tag == KAOS_FS_INDEX_REMOVE && query::pseudo(name)) {
		return Step::fail(kNotAllowed); // the four that every volume has (§4.8)
	}
	return r.tag == KAOS_FS_INDEX_CREATE ? volume_.index_create(name, low(r.word(1)))
	                                     : volume_.index_remove(name);
}

// QUERY. 0: a directory's fid with QUERY; 1: flags; 2: a cookie for the updates; the text.
Step Core::query(uint32_t session, const Request& r, Answer& a)
{
	const Fid* f = fid(session, low(r.word(0)));
	if (f == nullptr || f->ino == kDead) {
		return Step::fail(f == nullptr ? kFileError : kEntryNotFound);
	}
	if ((f->rights & KAOS_FS_QUERY) == 0) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	kaos_node_info info{};
	if (const Step s = volume_.stat(f->ino, info); !s.done()) {
		return s;
	}
	if (!is_dir(info.mode)) {
		return Step::fail(kNotADirectory);
	}
	const auto flags = low(r.word(1));
	if ((flags & ~uint32_t{KAOS_FS_QUERY_SCAN | KAOS_FS_QUERY_LIVE | KAOS_FS_QUERY_PARSE_ONLY}) !=
	    0) {
		return refuse(KAOS_FS_BAD_REQUEST);
	}
	if ((flags & KAOS_FS_QUERY_LIVE) != 0 && !notices_ready(session)) {
		return refuse(KAOS_FS_BAD_REQUEST); // the updates need a ring: NOTICES comes first
	}
	auto q = std::make_unique<Query>();
	VolumeIndexes indexes(volume_);
	fault_ = query::parse(chars(r.text), q->predicate);
	if (fault_.error == query::kNone) {
		fault_ = query::annotate(q->predicate, indexes);
	}
	if (fault_.error != query::kNone) {
		return Step::fail(kBadValue);
	}
	if ((flags & KAOS_FS_QUERY_PARSE_ONLY) != 0) {
		a.count = 2;
		return {};
	}
	fault_ = query::plan(q->predicate, indexes, (flags & KAOS_FS_QUERY_SCAN) != 0, q->plan);
	if (fault_.error != query::kNone) {
		if (q->plan.busy) {
			fault_ = {};
			return Step::fail(kBusy); // an index that it needs is being built
		}
		return Step::fail(kBadValue);
	}
	uint32_t mine = 0, live = 0;
	uint64_t number = 1;
	for (const auto& other : queries_) {
		mine += other->session == session ? 1 : 0;
		live += other->live ? 1 : 0;
	}
	q->live = (flags & KAOS_FS_QUERY_LIVE) != 0;
	if (mine >= kQueriesOfSession || queries_.size() >= kQueriesOfServer ||
	    (q->live && live >= kLiveOfServer)) {
		return Step::fail(kNoMemory);
	}
	while (query_of(session, number) != nullptr) {
		number++;
	}
	q->session = session;
	q->number = number;
	q->id = ++query_serial_;
	q->cookie = r.word(2);
	q->directory = f->ino;
	q->rights = f->rights;
	a.words[0] = number;
	a.words[1] = q->plan.scan ? 1 : 0;
	a.count = 2;
	live_count(q->live ? 1 : 0);
	queries_.push_back(std::move(q));
	return {};
}

// Is `directory` the query's own, or beneath it? What was found out is remembered for the rest
// of this step: a directory may be moved between two steps (§4.6).
Step Core::query_beneath(const Query& q, Ino directory, bool& yes)
{
	if (const auto it = beneath_memory_.find(directory); it != beneath_memory_.end()) {
		yes = it->second;
		return {};
	}
	const Step s = beneath(directory, q.directory, yes);
	if (s.done() && beneath_memory_.size() < kMemory) {
		beneath_memory_[directory] = yes;
	}
	return s;
}

// Does the entry belong to the query's answer? `branch`: the one whose driver brought the node.
Step Core::query_judge(const Query& q, size_t branch, Ino node, Ino directory,
                       const std::string& name, bool& yes, uint8_t& type)
{
	yes = false;
	bool below = false;
	if (const Step s = query_beneath(q, directory, below); !s.done()) {
		// A directory that has gone meanwhile has nothing in it.
		return s.miss() ? s : Step{};
	}
	if (!below) {
		return {}; // what is not beneath is not evaluated
	}
	NodeEntry entry(volume_, node, name);
	const query::Truth t = query::evaluate(q.predicate, entry);
	if (t != query::Truth::True) {
		return t == query::Truth::Miss ? Step::missed() : Step{};
	}
#if defined(KAOS_QUERY_FLAW_NO_DEDUPE)
	const size_t earlier = branch - branch; // the control: every branch returns what it brings
#else
	const size_t earlier = branch;
#endif
	// An earlier branch's driver would have brought it: it was returned there (§4.6).
	for (size_t i = 0; i < earlier && i < q.plan.branches.size(); i++) {
		const query::Truth b = query::brought(q.predicate, q.plan.branches[i], entry);
		if (b != query::Truth::False) {
			return b == query::Truth::Miss ? Step::missed() : Step{};
		}
	}
	query::u64 size = 0;
	query::i64 modified = 0, created = 0;
	if (entry.stat(size, modified, created) == query::Entry::Miss) {
		return Step::missed();
	}
	type = uint8_t((entry.info().mode & KAOS_MODE_TYPE) >> 12);
	yes = true;
	return {};
}

// One step: at most kStep candidates out of kKeys keys, each under all of its names, into
// `q.pending`.
Step Core::query_step(Query& q)
{
#if !defined(KAOS_QUERY_FLAW_FLOOR_MEMORY)
	beneath_memory_.clear();
#endif
	uint32_t keys = 0;
	for (uint32_t candidates = 0; candidates < kStep && !q.end; candidates++) {
		Ino node = 0;
		std::string key;
		const bool scan = q.plan.scan;
		if (scan) {
			if (const Step s = volume_.node_next(q.node, node); !s.done()) {
				return s;
			}
			if (node == 0) {
				q.end = true;
				break;
			}
			q.node = node;
		} else {
			if (q.branch >= q.plan.branches.size()) {
				q.end = true;
				break;
			}
			const query::Branch& b = q.plan.branches[q.branch];
			const query::Term& driver = q.predicate.terms[size_t(b.driver)];
			const std::string& after = q.key.empty() ? b.range.from : q.key;
			Step s;
			bool fits = false, past = true;
			const auto wanted = [&](std::string_view k) {
				past = !b.range.open && k.substr(0, b.range.to.size()) > b.range.to;
				fits = k.size() >= 8 && query::could(driver, k.substr(0, k.size() - 8));
				return ++keys >= kKeys || past || fits;
			};
			if (!b.range.never) {
				s = volume_.index_next(
				    driver.attribute,
				    {reinterpret_cast<const uint8_t*>(after.data()), after.size()}, key, wanted);
			}
			if (s.miss()) {
				return s;
			}
			if (key.size() < 8 || !s.done() || past) {
				q.branch++;
				q.key.clear();
				continue;
			}
			q.key = key;
			if (!fits) {
				break; // enough keys for one step; the next one goes on behind this one
			}
			node = ino_of(key);
		}
		const bool by_name =
		    !scan &&
		    q.predicate.terms[size_t(q.plan.branches[q.branch].driver)].attribute == query::kName;
		uint64_t cookie[2] = {0, 0};
		for (;;) {
			Ino directory = 0;
			std::string name;
			bool more = false;
			if (const Step s = volume_.names_of(node, cookie, directory, name, more); !s.done()) {
				return s;
			}
			if (directory == 0) {
				break;
			}
			// An index of names has a key for each name: this key's name alone, or a node
			// with two names that match would be there four times.
			const bool this_key = !by_name || query::name_key(name) ==
			                                      std::string_view(key).substr(0, key.size() - 8);
			bool yes = false;
			uint8_t type = 0;
			if (this_key) {
				const Step s = query_judge(q, q.branch, node, directory, name, yes, type);
				if (!s.done()) {
					return s;
				}
			}
			if (yes) {
				kaos_fs_dirent d{};
				const size_t padded = (name.size() + 8) & ~size_t{7};
				d.ino = node;
				d.size = uint16_t(sizeof d + padded + 16);
				d.type = type;
				d.name_length = uint8_t(name.size());
				append(q.pending, d);
				const size_t at = q.pending.size();
				q.pending.resize(at + padded, 0);
				std::memcpy(q.pending.data() + at, name.data(), name.size());
				append(q.pending, uint64_t{directory});
				append(q.pending, token(q, node));
			}
			if (!more) {
				break;
			}
		}
	}
	return {};
}

// QUERY_NEXT. 0: the query's number; 1: where the records may go, as WALK's word 3 says it, or 0
// to close the query. The answer: 0: bytes; 1: bit 0 the end.
Step Core::query_next(uint32_t session, const Request& r, Answer& a)
{
	Query* const q = query_of(session, r.word(0));
	if (q == nullptr) {
		return Step::fail(kBadValue);
	}
	const uint64_t place = r.word(1);
	if (place == 0) {
		live_count(q->live ? -1 : 0);
		std::erase_if(queries_, [&](const auto& each) { return each.get() == q; });
		return {};
	}
	const size_t inline_room = KAOS_FS_INLINE + 40 - 16;
	size_t room = place & 0xFFFFFFFF;
	if ((place & KAOS_FS_PLACE_IN_AREA) == 0) {
		room = std::min(room, inline_room);
	}
	if (q->pending.empty() && !q->end) {
		Query work = *q; // what a Miss must leave as it was
		volume_.behind(work.plan.scan);
		const Step s = query_step(work);
		volume_.behind(false);
		if (!s.done()) {
			return s;
		}
		*q = std::move(work);
	}
	size_t take = 0;
	while (take < q->pending.size()) {
		kaos_fs_dirent d{};
		std::memcpy(&d, q->pending.data() + take, sizeof d);
		if (take + d.size > room) {
			break;
		}
		take += d.size;
	}
	if (take == 0 && !q->pending.empty()) {
		return refuse(KAOS_FS_LIMIT); // not one record fits there
	}
	a.bytes.assign(q->pending.begin(), q->pending.begin() + ptrdiff_t(take));
	q->pending.erase(q->pending.begin(), q->pending.begin() + ptrdiff_t(take));
	a.words[0] = take;
	a.words[1] = q->end && q->pending.empty() ? 1 : 0;
	a.count = 2;
	return {};
}

// REDEEM with a token in the place of a capability. 0: the fid to make, and rights above it;
// 1: the token; 2: the query's number; 3: the node. The fid's rights are those of the query's
// fid at most, its floor the query's directory.
Step Core::redeem_token(uint32_t session, const Request& r, Answer& a)
{
	const Query* const q = query_of(session, r.word(2));
	if (q == nullptr || r.word(3) == 0 || token(*q, r.word(3)) != r.word(1)) {
		return Step::fail(kBadValue);
	}
	uint32_t rights = high(r.word(0)) != 0 ? high(r.word(0)) : q->rights;
	if (!narrow(q->rights, rights)) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	const Ino node = r.word(3);
	kaos_node_info info{};
	if (const Step s = stat(node, rights, info); !s.done()) {
		return s;
	}
	int32_t status = 0;
	if (new_fid(session, low(r.word(0)), node, q->directory, rights, status) == nullptr) {
		return refuse(uint32_t(status));
	}
	a.words[0] = rights;
	a.count = 1;
	append(a.bytes, info);
	return {};
}

} // namespace kaos::fsserver
