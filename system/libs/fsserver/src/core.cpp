// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.2 §3.5, §4.3, §4.8, §4.9, §4.12: the tables in the state memory, the calls on a fid, the
// ring's requests, locks, and what a new server keeps of the old one's.
#include "internal.hpp"

#include <algorithm>

namespace kaos::fsserver {

Core::Core(Volume& volume, std::span<uint8_t> state, uint32_t volume_id)
    : volume_(volume), volume_id_(volume_id),
      header_(reinterpret_cast<kaos_fs_state_header*>(state.data())),
      sessions_(reinterpret_cast<kaos_fs_state_session*>(header_ + 1)),
      fids_(reinterpret_cast<Fid*>(sessions_ + KAOS_FS_SESSIONS)),
      exports_(reinterpret_cast<Export*>(fids_ + KAOS_FS_FIDS)),
      names_(reinterpret_cast<uint8_t*>(exports_ + KAOS_FS_EXPORTS)), live_(KAOS_FS_SESSIONS)
{
	make_notices();
}

void Core::adopt()
{
	if (header_->magic != KAOS_FS_STATE_MAGIC || header_->version != KAOS_FS_VERSION) {
		// The first server of this volume, or a memory that is not one: nothing is kept. Only what
		// was written is cleared, so that pages which were never used are not made now.
		if (header_->magic != 0) {
			std::memset(sessions_, 0, kStateBytes - sizeof *header_);
		}
		*header_ = {};
		header_->magic = KAOS_FS_STATE_MAGIC;
		header_->version = KAOS_FS_VERSION;
	}
	header_->mounts++;
	const uint64_t durable = volume_.durable_txn();
	header_->durable_txn = durable;
	sessions_used_ = exports_used_ = 0;
	free_fids_.clear();
	free_exports_.clear();
	free_names_.clear();
	kept_.clear();
	for (uint32_t i = 0; i < KAOS_FS_SESSIONS; i++) {
		live_[i] = {};
		sessions_used_ += (sessions_[i].state & 0xFFFF) == 1 ? 1 : 0;
	}
	std::vector<bool> name_used(KAOS_FS_STATE_NAMES);
	for (uint32_t i = KAOS_FS_FIDS; i-- != 0;) {
		Fid& f = fids_[i];
		const bool sane = f.ino != 0 && f.session < KAOS_FS_SESSIONS &&
		                  (sessions_[f.session].state & 0xFFFF) == 1 &&
		                  f.number < KAOS_FS_FIDS_PER_SESSION &&
		                  (f.rights & ~uint32_t{KAOS_FS_RIGHTS}) == 0;
		Session* s = sane ? &live_[f.session] : nullptr;
		if (s != nullptr && s->fids.empty()) {
			s->fids.resize(KAOS_FS_FIDS_PER_SESSION);
		}
		if (!sane || s->fids[f.number] != 0) {
			f = {};
			free_fids_.push_back(i);
			continue;
		}
		s->fids[f.number] = i + 1;
		s->used++;
		if (f.ino != kDead && !volume_.exists(f.ino)) {
			f.ino = kDead; // B_ENTRY_NOT_FOUND from now on
		}
		if (f.ino != kDead) {
			keep(f.ino);
#if !defined(KAOS_FS_FLAW_NO_LOST)
			if (f.txn != kLost && f.txn > durable) {
				f.txn = kLost; // what it wrote is gone, and it will hear of it once
			}
#endif
		}
	}
	for (uint32_t i = KAOS_FS_EXPORTS; i-- != 0;) {
		Export& e = exports_[i];
		const bool entry = e.kind == 1;
		const bool sane =
		    e.ino != 0 && e.kind <= 1 && (e.rights & ~uint32_t{KAOS_FS_RIGHTS}) == 0 &&
		    (!entry || (e.name < KAOS_FS_STATE_NAMES && !name_used[e.name] && e.name_length != 0));
		if (!sane) {
			const uint32_t serial = e.serial;
			e = {};
			e.serial = serial; // a serial is never used again
			free_exports_.push_back(i);
			continue;
		}
		exports_used_++;
		if (entry) {
			name_used[e.name] = true;
		}
		if (e.session < KAOS_FS_SESSIONS && (sessions_[e.session].state & 0xFFFF) == 1) {
			live_[e.session].exports++;
		} else {
			e.session = kMasterSession;
		}
		if (e.ino != kDead && !volume_.exists(e.ino)) {
			e.ino = kDead;
		}
		if (e.ino != kDead && !entry) {
			keep(e.ino);
		}
	}
	for (uint32_t i = KAOS_FS_STATE_NAMES; i-- != 0;) {
		if (!name_used[i]) {
			free_names_.push_back(i);
		}
	}
}

// ---- The tables ----

kaos_fs_state_session* Core::session_of(uint64_t badge, uint32_t& index)
{
	index = uint32_t(badge & 0xFFFF);
	if ((badge & kSessionBadge) == 0 || (badge & kExportBadge) != 0 || index >= KAOS_FS_SESSIONS) {
		return nullptr;
	}
	const uint32_t serial = uint32_t(badge >> 16) & 0xFFFF;
	kaos_fs_state_session& s = sessions_[index];
	return s.state == (serial << 16 | 1) ? &s : nullptr;
}

Core::Fid* Core::fid(uint32_t session, uint64_t number)
{
	const Session& s = live_[session];
	if (number >= s.fids.size() || s.fids[number] == 0) {
		return nullptr;
	}
	return &fids_[s.fids[number] - 1];
}

Core::Fid* Core::new_fid(uint32_t session, uint64_t number, Ino node, Ino floor, uint32_t rights,
                         int32_t& status)
{
	Session& s = live_[session];
	if (number >= KAOS_FS_FIDS_PER_SESSION) {
		status = KAOS_FS_BAD_REQUEST;
		return nullptr;
	}
	if (s.fids.empty()) {
		s.fids.resize(KAOS_FS_FIDS_PER_SESSION);
	}
	if (s.fids[number] != 0) {
		status = KAOS_FS_EXISTS;
		return nullptr;
	}
	if (free_fids_.empty()) {
		status = KAOS_FS_NO_MEMORY;
		return nullptr;
	}
	if (node == 0) {
		return &fids_[free_fids_.back()]; // only asked whether one could be made
	}
	const uint32_t at = free_fids_.back();
	free_fids_.pop_back();
	Fid& f = fids_[at];
	f = {.ino = node,
	     .floor = floor,
	     .txn = 0,
	     .rights = rights,
	     .session = uint16_t(session),
	     .number = uint16_t(number)};
	s.fids[number] = at + 1;
	s.used++;
	keep(node);
	return &f;
}

void Core::close_fid(uint32_t session, uint32_t number)
{
	Session& s = live_[session];
	if (number >= s.fids.size() || s.fids[number] == 0) {
		return; // no error (§4.3)
	}
	const uint32_t at = s.fids[number] - 1;
	Fid& f = fids_[at];
	if (f.ino != kDead) {
		unlock(f);
		let_go(f.ino);
		if ((f.rights & KAOS_FS_WRITE) != 0) {
			note_closed(f.ino);
		}
	}
	f = {};
	s.fids[number] = 0;
	s.used--;
	free_fids_.push_back(at);
}

Core::Export* Core::export_of(uint64_t value)
{
	const uint32_t at = uint32_t(value & 0xFFFF);
	if ((value & kExportBadge) == 0 || (value & kSessionBadge) != 0 || at >= KAOS_FS_EXPORTS) {
		return nullptr;
	}
	Export& e = exports_[at];
	return e.ino != 0 && e.serial == uint32_t(value >> 16) ? &e : nullptr;
}

Core::Export* Core::new_export(uint32_t session, int32_t& status)
{
	if (free_exports_.empty() ||
	    (session != kMasterSession && live_[session].exports >= KAOS_FS_EXPORTS_PER_SESSION)) {
		status = KAOS_FS_NO_MEMORY;
		return nullptr;
	}
	Export& e = exports_[free_exports_.back()];
	free_exports_.pop_back();
	const uint32_t serial = e.serial + 1;
	e = {};
	e.serial = serial;
	e.session = uint16_t(session);
	if (session != kMasterSession) {
		live_[session].exports++;
	}
	exports_used_++;
	return &e;
}

void Core::drop_export(Export& e)
{
	if (e.kind == 1) {
		free_names_.push_back(e.name);
	} else if (e.ino != kDead) {
		let_go(e.ino);
	}
	if (e.session != kMasterSession && live_[e.session].exports != 0) {
		live_[e.session].exports--;
	}
	const uint32_t serial = e.serial;
	e = {};
	e.serial = serial;
	exports_used_--;
	free_exports_.push_back(uint32_t(&e - exports_));
}

std::string_view Core::name_of(const Export& e) const
{
	return {reinterpret_cast<const char*>(names_) + size_t{e.name} * KAOS_FS_STATE_NAME_SIZE,
	        e.name_length};
}

void Core::keep(Ino node)
{
	if (kept_[node]++ == 0) {
		volume_.hold(node);
	}
}

void Core::let_go(Ino node)
{
	const auto it = kept_.find(node);
	if (it != kept_.end() && --it->second == 0) {
		kept_.erase(it);
		volume_.release(node);
	}
}

void Core::badge_gone(uint64_t value)
{
	uint32_t index = 0;
	if (Export* e = export_of(value)) {
		drop_export(*e);
	} else if (kaos_fs_state_session* s = session_of(value, index)) {
		Session& mine = live_[index];
		end_notices(index);
		end_queries(index);
		for (uint32_t n = 0; n < mine.fids.size(); n++) {
			close_fid(index, n);
		}
		if (mine.exports != 0) {
			// Its exports live as long as their own handles; they are nobody's now.
			for (uint32_t i = 0; i < KAOS_FS_EXPORTS; i++) {
				if (exports_[i].ino != 0 && exports_[i].session == index) {
					exports_[i].session = kMasterSession;
				}
			}
		}
		mine = {};
		s->state &= ~uint32_t{0xFFFF}; // free; the count of its uses stays
		s->koid = 0;
		s->flags = 0;
		sessions_used_--;
	}
}

bool Core::peek(uint64_t badge, uint64_t number, Ino& node, uint32_t& rights)
{
	uint32_t session = 0;
	if (session_of(badge, session) == nullptr) {
		return false;
	}
	const Fid* f = fid(session, number);
	if (f == nullptr || f->ino == kDead) {
		return false;
	}
	node = f->ino;
	rights = f->rights;
	return true;
}

uint32_t Core::fids_of_others(uint64_t koid, uint64_t (*users)[3]) const
{
	uint32_t n = 0;
	size_t known = 0;
	for (uint32_t i = 0; i < KAOS_FS_SESSIONS; i++) {
		if ((sessions_[i].state & 0xFFFF) == 1 && sessions_[i].koid != koid) {
			n += live_[i].used;
			const uint64_t whose = sessions_[i].koid;
			if (users != nullptr && live_[i].used != 0 && known < 3 &&
			    std::find(*users, *users + known, whose) == *users + known) {
				(*users)[known++] = whose;
			}
		}
	}
	return n;
}

// ---- Locks (§4.9) ----

bool Core::node_locked(Ino node, const Fid& by) const
{
	const auto it = locks_.find(node);
	return it != locks_.end() && it->second.node != 0 && it->second.node != place(by) + 1;
}

void Core::unlock(const Fid& f)
{
	const auto it = locks_.find(f.ino);
	if (it == locks_.end()) {
		return;
	}
	Locks& l = it->second;
	const uint32_t me = place(f) + 1;
	const size_t before = l.shared.size();
	std::erase(l.shared, me);
	bool changed = before != l.shared.size();
	if (l.exclusive == me) {
		l.exclusive = 0;
		changed = true;
	}
	if (l.node == me) {
		l.node = 0;
		changed = true;
	}
	if (l.shared.empty() && l.exclusive == 0 && l.node == 0) {
		locks_.erase(it);
	}
	unlocks_ += changed ? 1 : 0;
}

Step Core::lock(uint32_t session, const Request& r, Answer& a)
{
	Fid* f = fid(session, low(r.word(0)));
	if (f == nullptr) {
		return Step::fail(kFileError);
	}
	if ((f->rights & KAOS_FS_READ) == 0) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	const uint32_t op = high(r.word(0)), me = place(*f) + 1;
	if (op == KAOS_FS_LOCK_UNLOCK) {
		unlock(*f);
		return {};
	}
	if (op > KAOS_FS_LOCK_NODE) {
		return refuse(KAOS_FS_BAD_REQUEST);
	}
	Locks& l = locks_[f->ino];
	if (op == KAOS_FS_LOCK_NODE) {
		if (l.node != 0 && l.node != me) {
			return Step::fail(kBusy); // as in BeOS: it does not wait
		}
		l.node = me;
		return {};
	}
	const bool others_share =
	    std::ranges::any_of(l.shared, [me](uint32_t who) { return who != me; });
	const bool taken =
	    (l.exclusive != 0 && l.exclusive != me) || (op == KAOS_FS_LOCK_EXCLUSIVE && others_share);
	if (taken) {
		if ((r.word(1) & KAOS_FS_LOCK_NO_WAIT) != 0) {
			return Step::fail(kGeneral + 11); // B_WOULD_BLOCK
		}
		a.wait = true;
		return {};
	}
	// What this fid had gives way to what it asks for now, as with flock().
	std::erase(l.shared, me);
	l.exclusive = 0;
	if (op == KAOS_FS_LOCK_SHARED) {
		l.shared.push_back(me);
	} else {
		l.exclusive = me;
	}
	return {};
}

// ---- Writes that were lost (§4.12) ----

int32_t Core::lost(Fid& f)
{
	if (f.txn != kLost) {
		return kOk;
	}
	f.txn = 0; // told once
	return kIoError;
}

void Core::wrote(Fid& f)
{
	if (f.txn != kLost) {
		f.txn = volume_.open_txn();
	}
}

// ---- Calls ----

Step Core::stat(Ino node, uint32_t rights, kaos_node_info& out)
{
	out = {};
	const Step s = volume_.stat(node, out);
	if (!s.done()) {
		return s;
	}
	out.rights = rights;
	out.volume = volume_id_;
	if (covered_.contains(node)) {
		out.flags |= KAOS_NODE_COVERED;
	}
	return {};
}

Answer Core::call(const Request& r)
{
	Answer a;
	Step s;
	uint32_t session = 0;
	fault_ = {};
	if (r.tag == KAOS_FS_PROBE) {
		if (r.badge == KAOS_FS_BADGE_MASTER && r.word(0) != 0) {
			volume_.memory_share(r.word(0));
		}
		a.words[0] = KAOS_FS_VERSION;
		a.words[1] = volume_id_;
		a.count = 3;
		return a;
	}
	if (r.badge == KAOS_FS_BADGE_MASTER) {
		s = call_master(r, a);
	} else if (const kaos_fs_state_session* state = session_of(r.badge, session)) {
		s = call_fid(session, *state, r, a);
	} else {
		s = refuse(KAOS_FS_NOT_ALLOWED); // an export's badge is not a session (§4.6)
	}
	if (s.miss()) {
		a = {};
		a.miss = true;
	} else if (!s.done()) {
		a = {};
		if (s.status > 0) {
			a.tag = uint64_t(s.status);
		} else {
			a.tag = KAOS_FS_ERROR;
			a.words[0] = uint64_t(int64_t{s.status});
			a.count = 1;
			if (fault_.error != query::kNone) { // where the text is wrong, and how (LLD-06.5 §3.2)
				a.words[1] = fault_.place;
				a.words[2] = fault_.error;
				a.count = 3;
			}
		}
	}
	return a;
}

// TEND (LLD-06.4 §4.12). 0: op; 1: a fid with MANAGE; 2: of the bad blocks, the first that is
// wanted. The reply is the state after the op.
Step Core::tend_call(uint32_t session, const Request& r, Answer& a)
{
	const Fid* f = fid(session, low(r.word(1)));
	if (f == nullptr || f->ino == kDead) {
		return Step::fail(f == nullptr ? kFileError : kEntryNotFound);
	}
	if ((f->rights & KAOS_FS_MANAGE) == 0) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	const uint64_t op = r.word(0);
	if (op == KAOS_FS_TEND_SCRUB || op == KAOS_FS_TEND_SCRUB_STOP) {
		if (const Step s = volume_.scrub(op == KAOS_FS_TEND_SCRUB); !s.done()) {
			return s;
		}
	} else if (op == KAOS_FS_TEND_AUTO_ON || op == KAOS_FS_TEND_AUTO_OFF) {
		if (const Step s = volume_.automatic(op == KAOS_FS_TEND_AUTO_ON); !s.done()) {
			return s;
		}
	} else if (op != KAOS_FS_TEND_STATE) {
		return refuse(KAOS_FS_UNSUPPORTED); // the defragmenter's
	}
	kaos_fs_tend state{};
	kaos_fs_bad bad[KAOS_FS_BAD_MAX]{};
	size_t count = 0;
	if (const Step s = volume_.scrub_state(r.word(2), bad, count, state); !s.done()) {
		return s;
	}
	append(a.bytes, state);
	for (size_t i = 0; i < count; i++) {
		append(a.bytes, bad[i]);
	}
	return {};
}

Step Core::call_master(const Request& r, Answer& a)
{
	switch (r.tag) {
	case KAOS_FS_SESSION: {
		uint32_t at = 0;
		while (at < KAOS_FS_SESSIONS && (sessions_[at].state & 0xFFFF) != 0) {
			at++;
		}
		if (at == KAOS_FS_SESSIONS) {
			return refuse(KAOS_FS_NO_MEMORY);
		}
		kaos_fs_state_session& s = sessions_[at];
		const uint32_t serial = ((s.state >> 16) + 1) & 0xFFFF;
		s = {.koid = r.word(1),
		     .flags = low(r.word(0)) & (kSessionById | kSessionSystem),
		     .state = serial << 16 | 1};
		live_[at] = {};
		sessions_used_++;
		a.mint = kSessionBadge | uint64_t{serial} << 16 | at;
		return {};
	}
	case KAOS_FS_ROOT: {
		uint32_t rights = low(r.word(0));
		if (!narrow(KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY}, rights)) {
			return refuse(KAOS_FS_BAD_REQUEST);
		}
		const Ino node = r.word(2) != 0 ? r.word(2) : volume_.root();
		kaos_node_info info{};
		const Step s = volume_.stat(node, info);
		if (!s.done()) {
			return s;
		}
		if (!is_dir(info.mode)) {
			return Step::fail(kNotADirectory);
		}
		int32_t status = 0;
		Export* e = new_export(kMasterSession, status);
		if (e == nullptr) {
			return refuse(uint32_t(status));
		}
		e->ino = node;
		e->floor = (r.word(1) & KAOS_FS_ROOT_NO_FLOOR) != 0 ? 0 : node;
		e->rights = rights;
		keep(node);
		a.mint = kExportBadge | uint64_t{e->serial} << 16 | uint64_t(e - exports_);
		return {};
	}
	case KAOS_FS_COVER: {
		const Export* e = r.own_badge ? export_of(r.given) : nullptr;
		if (e == nullptr || e->kind != 0 || e->ino == kDead) {
			return refuse(KAOS_FS_BAD_REQUEST);
		}
		if (r.word(0) != 0) {
			covered_[e->ino] = r.word(1);
		} else {
			covered_.erase(e->ino);
		}
		a.words[0] = e->ino;
		a.count = 1;
		return {};
	}
	case KAOS_FS_IDENTIFY:
		return describe(r, a, true);
	case KAOS_FS_STOP:
		if (uint64_t users[3]{};
		    (r.word(0) & KAOS_FS_STOP_EVEN_IF) == 0 && fids_of_others(r.word(1), &users) != 0) {
			a.tag = KAOS_FS_BUSY; // and by whom (§4.14)
			std::copy_n(users, 3, a.words);
			a.count = 3;
			return {};
		}
		{
			const Step s = volume_.sync(0, false);
			stopped_ = s.done();
			return s;
		}
	case KAOS_FS_RESIZED:
		return {};
	default:
		return refuse(KAOS_FS_BAD_REQUEST);
	}
}

Step Core::call_fid(uint32_t session, const kaos_fs_state_session& state, const Request& r,
                    Answer& a)
{
	// Those that have no fid in word 0, or two.
	switch (r.tag) {
	case KAOS_FS_WALK:
		return walk(session, r, a);
	case KAOS_FS_CLOSE: {
		const uint64_t n = r.word(0);
		if (n > KAOS_FS_CLOSE_MAX) {
			return refuse(KAOS_FS_BAD_REQUEST);
		}
		int32_t status = kOk;
		for (uint64_t i = 0; i < n; i++) {
			const uint64_t word = r.word(1 + i / 2);
			const uint32_t number = i % 2 == 0 ? low(word) : high(word);
			if (Fid* f = fid(session, number); f != nullptr && lost(*f) != kOk) {
				status = kIoError; // it is closed all the same
			}
			close_fid(session, number);
		}
		return status == kOk ? Step{} : Step::fail(status);
	}
	case KAOS_FS_RENAME_CALL:
		return rename(session, r);
	case KAOS_FS_REMOVE:
		return remove(session, r);
	case KAOS_FS_LINK:
		return link(session, r);
	case KAOS_FS_EXPORT_CALL:
		return export_fid(session, state, r, a);
	case KAOS_FS_REDEEM:
		// With a query's token in the place of a capability (LLD-06.5 §3.2).
		return !r.own_badge && r.given == 0 && r.word(1) != 0 && r.word(2) != 0
		           ? redeem_token(session, r, a)
				   : redeem(session, r, a);
	case KAOS_FS_INDEX_CREATE:
	case KAOS_FS_INDEX_REMOVE:
	case KAOS_FS_INDEX_LIST:
		return index_call(session, r, a);
	case KAOS_FS_TEND:
		return tend_call(session, r, a);
	case KAOS_FS_QUERY_CALL:
		return query(session, r, a);
	case KAOS_FS_QUERY_NEXT:
		return query_next(session, r, a);
	case KAOS_FS_WATCH_CALL:
		return watch(session, r);
	case KAOS_FS_UNWATCH:
		return unwatch(session, r, a);
	case KAOS_FS_DESCRIBE:
		return describe(r, a, false);
	case KAOS_FS_LOCK:
		return lock(session, r, a);
	case KAOS_FS_INFO: {
		kaos_fs_info info{};
		const Step s = volume_.info(info);
		if (!s.done()) {
			return s;
		}
		info.volume = volume_id_;
		info.flags = volume_.capabilities();
		append(a.bytes, info);
		return {};
	}
	case KAOS_FS_BY_ID: {
		if ((state.flags & kSessionById) == 0) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		uint32_t rights = high(r.word(0));
		if (!narrow(KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY}, rights)) {
			return refuse(KAOS_FS_BAD_REQUEST);
		}
		kaos_node_info info{};
		const Step s = stat(r.word(1), rights, info);
		if (!s.done()) {
			return s;
		}
		int32_t status = 0;
		if (new_fid(session, low(r.word(0)), r.word(1), 0, rights, status) == nullptr) {
			return refuse(uint32_t(status));
		}
		a.words[0] = rights;
		a.count = 1;
		append(a.bytes, info);
		return {};
	}
	case KAOS_FS_NOTICES: // the transport's, which has the memory
		return refuse(KAOS_FS_UNSUPPORTED);
	default:
		break;
	}

	Fid* f = fid(session, low(r.word(0)));
	if (f == nullptr) {
		return low(r.word(0)) >= KAOS_FS_FIDS_PER_SESSION ? refuse(KAOS_FS_BAD_REQUEST)
		                                                  : Step::fail(kFileError);
	}
	if (f->ino == kDead) {
		return Step::fail(kEntryNotFound);
	}
	const auto need = [&](uint32_t rights) { return (f->rights & rights) == rights; };
	const std::string_view text = chars(r.text);
	switch (r.tag) {
	case KAOS_FS_DUP: {
		uint32_t rights = low(r.word(1));
		if (!narrow(f->rights, rights)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		int32_t status = 0;
		const Ino node = f->ino, floor = f->floor;
		if (new_fid(session, high(r.word(0)), node, floor, rights, status) == nullptr) {
			return refuse(uint32_t(status));
		}
		a.words[0] = rights;
		a.count = 1;
		return {};
	}
	case KAOS_FS_MAP: {
		// LLD-06.8 §4.7: the memory with the offset, for reading, and for writing if asked for.
		const uint32_t rights = high(r.word(0));
		constexpr uint32_t kBoth = uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE;
		if ((rights & KAOS_FS_READ) == 0 || (rights & ~kBoth) != 0) {
			return refuse(KAOS_FS_BAD_REQUEST);
		}
		const bool write = (rights & KAOS_FS_WRITE) != 0;
		if (!need(rights) || (write && (f->rights & KAOS_FS_APPEND_ONLY) != 0)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		uint64_t first = 0, bytes = 0, memory = 0;
		const Step s = volume_.map(f->ino, r.word(1), write, first, bytes, memory);
		if (s.kind == Step::Failed && s.status == kNotSupported) {
			return refuse(KAOS_FS_UNSUPPORTED);
		}
		if (s.done()) {
			a.words[0] = first;
			a.words[1] = bytes;
			a.count = 2;
			a.give = memory;
		}
		return s;
	}
	case KAOS_FS_STAT: {
		kaos_node_info info{};
		const Step s = stat(f->ino, f->rights, info);
		if (s.done()) {
			append(a.bytes, info);
		}
		return s;
	}
	case KAOS_FS_SET_STAT: {
		if (!need(KAOS_FS_WRITE)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		const Change c{.mask = high(r.word(0)),
		               .mode = low(r.word(1)),
		               .uid = low(r.word(2)),
		               .gid = high(r.word(2)),
		               .size = r.word(3),
		               .created = int64_t(r.word(4)),
		               .modified = int64_t(r.word(5)),
		               .accessed = int64_t(r.word(6))};
		if ((c.mask & KAOS_FS_SET_SIZE) != 0) {
			if (need(KAOS_FS_APPEND_ONLY)) {
				return refuse(KAOS_FS_NOT_ALLOWED);
			}
			if (node_locked(f->ino, *f)) {
				return Step::fail(kBusy);
			}
		}
		Live live;
		if (const Step before = live_before(live, f->ino); !before.done()) {
			return before;
		}
		const Step s = volume_.set_stat(f->ino, c);
		if (s.done()) {
			wrote(*f);
			// SET_*'s bits are B_STAT_*'s, but for the times.
			note_stat(
			    f->ino,
			    (c.mask & 0xF) |
			        ((c.mask & KAOS_FS_SET_CREATED) != 0 ? uint32_t{KAOS_FS_STAT_CREATION_TIME}
					                                     : 0) |
			        ((c.mask & KAOS_FS_SET_MODIFIED) != 0 ? uint32_t{KAOS_FS_STAT_MODIFICATION_TIME}
					                                      : 0) |
			        ((c.mask & KAOS_FS_SET_ACCESSED) != 0 ? uint32_t{KAOS_FS_STAT_ACCESS_TIME} : 0),
			    false);
			live_after(live, f->ino);
		}
		return s;
	}
	case KAOS_FS_PREALLOCATE: {
		if (!need(KAOS_FS_WRITE)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		if (r.word(2) == 0 || r.word(1) + r.word(2) < r.word(1)) {
			return Step::fail(kBadValue);
		}
		if (node_locked(f->ino, *f)) {
			return Step::fail(kBusy);
		}
		Live live;
		if (const Step before = live_before(live, f->ino); !before.done()) {
			return before;
		}
		const Step s = volume_.preallocate(f->ino, r.word(1), r.word(2));
		if (s.done()) {
			wrote(*f);
			note_stat(f->ino, KAOS_FS_STAT_SIZE | KAOS_FS_STAT_MODIFICATION_TIME, false);
			live_after(live, f->ino);
		}
		return s;
	}
	case KAOS_FS_SYMLINK: {
		const uint64_t n = r.word(1);
		if (!need(KAOS_FS_CREATE)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		if (n > text.size() || text.size() - n > KAOS_FS_PATH_MAX || text.size() == n) {
			return refuse(KAOS_FS_BAD_REQUEST);
		}
		if (const int32_t bad = name_status(text.substr(0, n)); bad != kOk) {
			return Step::fail(bad);
		}
		Ino made = 0;
		const Step s =
		    volume_.create(f->ino, text.substr(0, n), KAOS_MODE_LINK | 0777, text.substr(n), made);
		if (s.done()) {
			wrote(*f);
			a.words[0] = made;
			a.count = 1;
			made_entry(f->ino, text.substr(0, n), made);
		}
		return s;
	}
	case KAOS_FS_READ_LINK: {
		if (!need(KAOS_FS_READ)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		std::string target;
		const Step s = volume_.read_link(f->ino, target);
		if (s.done()) {
			a.words[0] = target.size();
			a.count = 1;
			append(a.bytes, std::string_view(target));
		}
		return s;
	}
	case KAOS_FS_PATH:
		return need(KAOS_FS_READ) ? path(*f, a) : refuse(KAOS_FS_NOT_ALLOWED);
	case KAOS_FS_ATTR_INFO: {
		if (!need(KAOS_FS_READ_ATTR)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		uint32_t type = 0;
		const Step s = volume_.attr_info(f->ino, text, type, a.words[1]);
		a.words[0] = type;
		a.count = 2;
		return s;
	}
	case KAOS_FS_ATTR_READ: {
		if (!need(KAOS_FS_READ_ATTR)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		a.bytes.resize(std::min<uint64_t>(r.word(2), KAOS_FS_INLINE - 24));
		uint32_t type = 0, count = 0;
		const Step s = volume_.attr_read(f->ino, text, r.word(1), a.bytes, type, a.words[1], count);
		a.bytes.resize(s.done() ? count : 0);
		a.words[0] = type;
		a.words[2] = count;
		a.count = 3;
		return s;
	}
	case KAOS_FS_ATTR_WRITE: {
		const uint32_t n = low(r.word(2));
		if (!need(KAOS_FS_WRITE_ATTR)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		if (n > text.size() || n == 0) {
			return refuse(KAOS_FS_BAD_REQUEST);
		}
		if (node_locked(f->ino, *f)) {
			return Step::fail(kBusy);
		}
		uint32_t count = 0;
		Live live;
		if (const Step before = live_before(live, f->ino); !before.done()) {
			return before;
		}
		bool there = false;
		if (const Step before = attr_there(f->ino, text.substr(0, n), there); !before.done()) {
			return before;
		}
		const Step s = volume_.attr_write(f->ino, text.substr(0, n), high(r.word(0)), r.word(1),
		                                  r.text.subspan(n),
		                                  (high(r.word(2)) & KAOS_FS_ATTR_TRUNCATE) != 0, count);
		if (s.done()) {
			wrote(*f);
			a.words[0] = count;
			a.count = 1;
			note_attr(f->ino, text.substr(0, n),
			          there ? KAOS_FS_ATTR_CHANGED : KAOS_FS_ATTR_CREATED, high(r.word(0)));
			live_after(live, f->ino);
		}
		return s;
	}
	case KAOS_FS_ATTR_REMOVE:
	case KAOS_FS_ATTR_RENAME: {
		const uint64_t n = r.tag == KAOS_FS_ATTR_REMOVE ? text.size() : r.word(1);
		if (!need(KAOS_FS_WRITE_ATTR)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		if (n > text.size() || n == 0 || (r.tag == KAOS_FS_ATTR_RENAME && n == text.size())) {
			return refuse(KAOS_FS_BAD_REQUEST);
		}
		if (node_locked(f->ino, *f)) {
			return Step::fail(kBusy);
		}
		Live live;
		if (const Step before = live_before(live, f->ino); !before.done()) {
			return before;
		}
		const Step s = r.tag == KAOS_FS_ATTR_REMOVE
		                   ? volume_.attr_remove(f->ino, text)
		                   : volume_.attr_rename(f->ino, text.substr(0, n), text.substr(n));
		if (s.done()) {
			wrote(*f);
			note_attr(f->ino, text.substr(0, n), KAOS_FS_ATTR_REMOVED, 0);
			if (r.tag == KAOS_FS_ATTR_RENAME) {
				note_attr(f->ino, text.substr(n), KAOS_FS_ATTR_CREATED, 0);
			}
			live_after(live, f->ino);
		}
		return s;
	}
	case KAOS_FS_ATTR_LIST: {
		if (!need(KAOS_FS_READ_ATTR)) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		AttrEntry e;
		const Step s = volume_.attr_list(f->ino, r.word(1), e);
		if (s.done()) {
			a.words[0] = e.name.empty() ? 0 : e.next;
			a.words[1] = e.type;
			a.words[2] = e.size;
			a.count = 3;
			append(a.bytes, std::string_view(e.name));
		}
		return s;
	}
	default:
		return refuse(KAOS_FS_BAD_REQUEST);
	}
}

// ---- The ring's requests (§4.8) ----

Done Core::ring(uint64_t badge, const kaos_fs_request& q, std::span<const uint8_t> from,
                std::span<uint8_t> to)
{
	Done d;
	d.completion.tag = q.tag;
	const auto end = [&](Step s) {
		d.miss = s.miss();
		d.completion.status = s.done() || s.miss() ? kOk : s.status;
		if (!s.done()) {
			d.completion.count = 0;
			d.completion.value = 0;
		}
		return d;
	};
	uint32_t session = 0;
	const bool attr = q.op == KAOS_FS_OP_READ_ATTR || q.op == KAOS_FS_OP_WRITE_ATTR;
	if (session_of(badge, session) == nullptr || q.op < KAOS_FS_OP_READ ||
	    q.op > KAOS_FS_OP_WRITE_ATTR || q.reserved[1] != 0 || q.reserved[2] != 0 ||
	    (!attr && q.reserved[0] != 0)) {
		return end(Step::fail(kBadValue));
	}
	Fid* f = fid(session, q.fid);
	if (f == nullptr) {
		return end(Step::fail(kFileError));
	}
	if (f->ino == kDead) {
		return end(Step::fail(kEntryNotFound));
	}
	const bool writes =
	    q.op == KAOS_FS_OP_WRITE || q.op == KAOS_FS_OP_APPEND || q.op == KAOS_FS_OP_WRITE_ATTR;
	const std::span<const uint8_t> source = writes ? from : std::span<const uint8_t>(to);
	if (q.op != KAOS_FS_OP_SYNC && (q.area > source.size() || q.length > source.size() - q.area)) {
		return end(Step::fail(kBadValue));
	}
	std::string_view name;
	if (attr) {
		if (q.name > from.size() || q.name_length > from.size() - q.name || q.name_length == 0) {
			return end(Step::fail(kBadValue));
		}
		name = chars(from.subspan(q.name, q.name_length));
	}
	const auto need = [&](uint32_t rights) { return (f->rights & rights) == rights; };
	uint32_t count = 0;
	Step s;
	switch (q.op) {
	case KAOS_FS_OP_READ:
		if (!need(KAOS_FS_READ)) {
			return end(Step::fail(kNotAllowed));
		}
		s = volume_.read(f->ino, q.offset, to.subspan(q.area, q.length), count);
		break;
	case KAOS_FS_OP_WRITE:
	case KAOS_FS_OP_APPEND: {
		if (!need(KAOS_FS_WRITE) || (q.op == KAOS_FS_OP_WRITE && need(KAOS_FS_APPEND_ONLY))) {
			return end(Step::fail(kNotAllowed));
		}
		if (const int32_t gone = lost(*f); gone != kOk) {
			return end(Step::fail(gone));
		}
		if (node_locked(f->ino, *f)) {
			return end(Step::fail(kBusy));
		}
		uint64_t offset = q.offset;
		if (q.op == KAOS_FS_OP_APPEND) {
			kaos_node_info info{};
			s = volume_.stat(f->ino, info);
			if (!s.done()) {
				return end(s);
			}
			offset = info.size;
		}
		Live live;
		if (const Step before = live_before(live, f->ino); !before.done()) {
			return end(before);
		}
		s = volume_.write(f->ino, offset, from.subspan(q.area, q.length), count);
		if (s.done()) {
			wrote(*f);
			note_stat(f->ino, KAOS_FS_STAT_SIZE | KAOS_FS_STAT_MODIFICATION_TIME, true);
			live_after(live, f->ino);
			if (count == 0 && q.length != 0) {
				s = Step::fail(kDeviceFull);
			}
			d.completion.value = q.op == KAOS_FS_OP_APPEND ? offset + count : 0;
		}
		break;
	}
	case KAOS_FS_OP_READDIR: {
		if (!need(KAOS_FS_READ)) {
			return end(Step::fail(kNotAllowed));
		}
		if (covered_.contains(f->ino)) {
			break; // what is in it cannot be reached (§4.5)
		}
		uint64_t cookie = q.offset;
		for (;;) {
			DirEntry e;
			s = volume_.read_dir(f->ino, cookie, e);
			if (!s.done()) {
				return end(s);
			}
			if (e.ino == 0) {
				cookie = 0;
				break;
			}
			const size_t size = (sizeof(kaos_fs_dirent) + e.name.size() + 7) & ~size_t{7};
			if (size > q.length - count) {
				if (count == 0) {
					return end(Step::fail(kBufferOverflow));
				}
				break;
			}
			const kaos_fs_dirent record{.ino = e.ino,
			                            .cookie = e.next,
			                            .size = uint16_t(size),
			                            .type = e.type,
			                            .name_length = uint8_t(e.name.size()),
			                            .reserved = 0,
			                            .reserved1 = 0};
			uint8_t* at = to.data() + q.area + count;
			std::memset(at, 0, size);
			std::memcpy(at, &record, sizeof record);
			std::copy(e.name.begin(), e.name.end(), at + sizeof record); // padded with 0 above
			count += uint32_t(size);
			cookie = e.next;
		}
		d.completion.value = cookie;
		break;
	}
	case KAOS_FS_OP_SYNC:
		if (const int32_t gone = lost(*f); gone != kOk) {
			return end(Step::fail(gone));
		}
		s = volume_.sync(f->ino, (q.flags & KAOS_FS_SYNC_DATA_ONLY) != 0);
		break;
	case KAOS_FS_OP_READ_ATTR: {
		if (!need(KAOS_FS_READ_ATTR)) {
			return end(Step::fail(kNotAllowed));
		}
		uint32_t type = 0;
		uint64_t size = 0;
		s = volume_.attr_read(f->ino, name, q.offset, to.subspan(q.area, q.length), type, size,
		                      count);
		d.completion.value = size;
		d.completion.reserved = type;
		break;
	}
	default: // WRITE_ATTR
		if (!need(KAOS_FS_WRITE_ATTR)) {
			return end(Step::fail(kNotAllowed));
		}
		if (node_locked(f->ino, *f)) {
			return end(Step::fail(kBusy));
		}
		Live live;
		if (const Step before = live_before(live, f->ino); !before.done()) {
			return end(before);
		}
		bool there = false;
		if (const Step before = attr_there(f->ino, name, there); !before.done()) {
			return end(before);
		}
		s = volume_.attr_write(f->ino, name, uint32_t(q.reserved[0]), q.offset,
		                       from.subspan(q.area, q.length),
		                       (q.flags & KAOS_FS_ATTR_TRUNCATE) != 0, count);
		if (s.done()) {
			wrote(*f);
			note_attr(f->ino, name, there ? KAOS_FS_ATTR_CHANGED : KAOS_FS_ATTR_CREATED,
			          uint32_t(q.reserved[0]));
			live_after(live, f->ino);
		}
		break;
	}
	d.completion.count = count;
	return end(s);
}

} // namespace kaos::fsserver
