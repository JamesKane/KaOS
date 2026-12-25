// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "roster.hpp"

#include <AppDefs.h>
#include <algorithm>
#include <iterator>

namespace kaos::registrar {

namespace {

constexpr uint32 kFileWhat = 'KROS';

// A tool's child is believed (HLD-03-D7), and is known by what it says.
std::string spawned_folder(const std::string& signature)
{
	return "spawned " + signature;
}

std::vector<Launched> take(std::vector<Launched>& from)
{
	std::vector<Launched> out;
	out.swap(from);
	return out;
}

} // namespace

// ---- A launch ----------------------------------------------------------------------------------

bool Roster::same_program(const Entry& e, const std::string& signature, const std::string& folder,
                          bool found)
{
	if (e.found && found) {
		return !signature.empty() && e.signature == signature;
	}
	return !folder.empty() && e.folder == folder;
}

Entry* Roster::stands_for(const std::string& signature, const std::string& folder, bool found,
                          const Exe& exe, uint32 flags, uint64 but)
{
	const uint32 mode = flags & kLaunchMask;
	if (mode == kMultiple) {
		return nullptr;
	}
	for (Entry& e : entries_) {
		if (e.id == but || !e.alive() || (e.flags & kService) != 0) {
			continue;
		}
		const bool same = mode == kSingle && exe && e.exe
		                      ? e.exe == exe
		                      : same_program(e, signature, folder, found);
		if (same) {
			return &e;
		}
	}
	return nullptr;
}

Roster::Begun Roster::join(Entry& there, std::vector<BMessage>&& messages, Launched&& answer,
                           kaos_koid_t from)
{
	Begun b;
	b.team = there.team;
	b.status = B_ALREADY_RUNNING;
	if (from != 0 && from == there.team) {
		messages.clear(); // it launches itself: a message would launch it again, for ever
	}
	if ((there.flags & kArgvOnly) != 0 && !messages.empty()) {
		messages.clear(); // it takes none
		b.status = B_BAD_VALUE;
	}
	if (there.state == State::Running) {
		b.running = true;
		b.to = there.messenger;
		b.messages = std::move(messages);
		b.answer = std::move(answer);
		return b;
	}
	if (there.queue.size() + messages.size() > kQueueMax) {
		b.running = true; // so that the caller answers
		b.status = B_BUSY;
		b.answer = std::move(answer);
		return b;
	}
	std::ranges::move(messages, std::back_inserter(there.queue));
	if (there.state == State::Started) {
		b.running = true;
		b.answer = std::move(answer);
	} else if (answer) {
		there.waiting.push_back(std::move(answer));
	}
	return b;
}

Roster::Begun Roster::begin(Wanted&& wanted, int64 now)
{
	Entry* const there =
	    stands_for(wanted.signature, wanted.folder, wanted.found, wanted.exe, wanted.flags, 0);
	if (there != nullptr) {
		return join(*there, std::move(wanted.messages), std::move(wanted.answer), wanted.from);
	}
	Entry e;
	e.id = next_++;
	e.signature = std::move(wanted.signature);
	e.folder = std::move(wanted.folder);
	e.found = wanted.found;
	e.exe = wanted.exe;
	e.ref = std::move(wanted.ref);
	e.path = std::move(wanted.path);
	e.flags = wanted.flags;
	e.launched = now;
	e.queue = std::move(wanted.messages);
	if (wanted.answer) {
		e.waiting.push_back(std::move(wanted.answer));
	}
	Begun b;
	b.id = e.id;
	entries_.push_back(std::move(e));
	return b;
}

std::vector<Roster::Begun> Roster::refine(uint64 id, const std::string& signature,
                                          const std::string& folder, bool found, uint32 flags)
{
	std::vector<Begun> out;
	Entry* const e = change(id);
	if (e == nullptr) {
		return out;
	}
	Entry* const there = stands_for(signature, folder, found, e->exe, flags, id);
	if (there == nullptr) {
		e->signature = signature;
		e->folder = folder;
		e->found = found;
		e->flags = flags;
		if ((flags & kArgvOnly) != 0) {
			e->queue.clear();
		}
		out.push_back({});
		out.back().id = id;
		return out;
	}
	std::vector<BMessage> queue = std::move(e->queue);
	std::vector<Launched> waiting = take(e->waiting);
	entries_.remove_if([&](const Entry& x) { return x.id == id; });
	out.push_back(join(*there, std::move(queue), {}, 0));
	for (Launched& w : waiting) {
		out.push_back(join(*there, {}, std::move(w), 0));
	}
	return out;
}

std::vector<Launched> Roster::started(uint64 id, kaos_koid_t team, kaos_koid_t thread)
{
	Entry* const e = change(id);
	if (e == nullptr) {
		return {};
	}
	e->team = team;
#ifndef KAOS_REGISTRAR_FLAW_LATE_START
	// Its thread runs already: it may have registered, or ended, before this one came here.
	if (e->state != State::Launching) {
		return take(e->waiting);
	}
#endif
	e->thread = thread;
	e->state = State::Started;
	return take(e->waiting);
}

std::vector<Launched> Roster::failed(uint64 id)
{
	Entry* const e = change(id);
	if (e == nullptr) {
		return {};
	}
	std::vector<Launched> out = take(e->waiting);
	entries_.remove_if([&](const Entry& x) { return x.id == id; });
	return out;
}

void Roster::drop_queue(uint64 id)
{
	Entry* const e = change(id);
	if (e != nullptr && e->state == State::Started) {
		e->queue.clear();
	}
}

// ---- What a team says --------------------------------------------------------------------------

Roster::Registered Roster::enroll(Registering&& who, int64 now)
{
	Registered out;
	std::string signature = std::move(who.signature);
	std::ranges::transform(signature, signature.begin(), [](char c) {
		return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
	});
	if (Entry* const e = find(who.team); e != nullptr && e->alive()) {
		if (e->signature != signature) {
			out.status = B_BAD_VALUE;
			return out;
		}
		out.id = e->id;
		out.fresh = e->state != State::Running;
		out.spawned = e->spawned;
		e->state = State::Running;
		e->messenger = who.messenger;
		e->leash = who.leash;
		e->thread = who.thread;
		out.queue.swap(e->queue);
		return out;
	}
	const Entry* const parent = by_team(who.badge);
	if (parent == nullptr || who.team == 0 || who.team == who.badge) {
		out.status = B_BAD_VALUE; // a badge without an entry, or an entry that has gone
		return out;
	}
	const bool believed = parent->tool();
#ifndef KAOS_REGISTRAR_FLAW_BELIEVED
	if (!believed && signature != parent->signature) {
		out.status = B_BAD_VALUE;
		return out;
	}
	const bool found = believed;
#else
	const bool found = true;
#endif
	const std::string folder = believed ? spawned_folder(signature) : parent->folder;
	// The registrar has not seen its file: what it says counts for the launch mode too.
	if (const Entry* const other = stands_for(signature, folder, found, {}, who.flags, 0);
	    other != nullptr) {
		out.status = B_ALREADY_RUNNING;
		out.other = other->team;
		return out;
	}
	Entry e;
	e.id = next_++;
	e.state = State::Running;
	e.team = who.team;
	e.thread = who.thread;
	e.signature = signature;
	e.folder = folder;
	e.found = found;
	e.spawned = true;
	e.flags = (who.flags & 0xff) | (parent->flags & (kTrustedTool | kService));
	e.grants = parent->grants;
	e.launched = now;
	e.messenger = who.messenger;
	e.leash = who.leash;
	out.id = e.id;
	out.fresh = out.spawned = true;
	entries_.push_back(std::move(e));
	return out;
}

bool Roster::unregister(kaos_koid_t team)
{
	Entry* const e = find(team);
	if (e == nullptr || e->state != State::Running) {
		return false;
	}
	e->messenger = BMessenger();
	e->flags |= kBackground;
	return true;
}

std::vector<Launched> Roster::ended(kaos_koid_t team, bool children, int64 now)
{
	Entry* const e = find(team);
	if (e == nullptr || !e->alive()) {
		return {};
	}
	std::vector<Launched> out = take(e->waiting);
	if (!children) {
		forget(team);
		return out;
	}
	e->state = State::Ended;
	e->messenger = BMessenger();
	e->queue.clear();
	e->rt_share = 0;
	e->launched = now;
	return out;
}

void Roster::forget(kaos_koid_t team)
{
	entries_.remove_if([&](const Entry& e) { return e.team == team && team != 0; });
}

void Roster::sweep(int64 before)
{
	entries_.remove_if([&](const Entry& e) { return !e.alive() && e.launched < before; });
}

void Roster::used(kaos_koid_t team, int64 now)
{
	if (Entry* const e = find(team); e != nullptr && !e->alive()) {
		e->launched = now;
	}
}

// ---- Questions ---------------------------------------------------------------------------------

Entry* Roster::find(kaos_koid_t team)
{
	const auto it =
	    std::ranges::find_if(entries_, [&](const Entry& e) { return team != 0 && e.team == team; });
	return it == entries_.end() ? nullptr : &*it;
}
Entry* Roster::change(uint64 id)
{
	const auto it = std::ranges::find(entries_, id, &Entry::id);
	return it == entries_.end() ? nullptr : &*it;
}
uint64 Roster::add(Entry&& entry)
{
	const uint64 id = next_++;
	entry.id = id;
	entries_.push_back(std::move(entry));
	return id;
}

const Entry* Roster::by_id(uint64 id) const
{
	const auto it = std::ranges::find(entries_, id, &Entry::id);
	return it == entries_.end() ? nullptr : &*it;
}
const Entry* Roster::by_team(kaos_koid_t team) const
{
	const auto it =
	    std::ranges::find_if(entries_, [&](const Entry& e) { return team != 0 && e.team == team; });
	return it == entries_.end() ? nullptr : &*it;
}
const Entry* Roster::by_signature(std::string_view signature) const
{
	for (const Entry& e : entries_) {
		if (e.found && e.alive() && e.team != 0 && e.signature == signature) {
			return &e;
		}
	}
	return nullptr;
}
const Entry* Roster::by_exe(const Exe& exe) const
{
	for (const Entry& e : entries_) {
		if (exe && e.exe == exe && e.alive() && e.team != 0) {
			return &e;
		}
	}
	return nullptr;
}
std::vector<const Entry*> Roster::all() const
{
	std::vector<const Entry*> out;
	for (const Entry& e : entries_) {
		if (e.alive() && e.team != 0) {
			out.push_back(&e);
		}
	}
	return out;
}
std::vector<kaos_koid_t> Roster::kept() const
{
	std::vector<kaos_koid_t> out;
	for (const Entry& e : entries_) {
		if (e.team != 0) {
			out.push_back(e.team);
		}
	}
	return out;
}
int32 Roster::rt_given() const
{
	int32 sum = 0;
	for (const Entry& e : entries_) {
		sum += e.alive() ? e.rt_share : 0;
	}
	return sum;
}

// ---- §3.5
// ----------------------------------------------------------------------------------------

status_t Roster::to(BMessage& file, const uint8 (&boot)[16]) const
{
	file.MakeEmpty();
	file.what = kFileWhat;
	if (file.AddInt32("version", 1) != B_OK ||
	    file.AddData("boot", B_RAW_TYPE, boot, sizeof boot) != B_OK) {
		return B_NO_MEMORY;
	}
	for (const Entry& e : entries_) {
		if (e.team == 0) {
			continue; // a launch in progress is lost with its registrar
		}
		BMessage m('KTEM');
		bool good =
		    m.AddInt64("team", int64(e.team)) == B_OK &&
		    m.AddInt64("thread", int64(e.thread)) == B_OK &&
		    m.AddString("signature", e.signature.c_str()) == B_OK &&
		    m.AddString("folder", e.folder.c_str()) == B_OK &&
		    m.AddString("path", e.path.c_str()) == B_OK &&
		    m.AddInt64("exe", e.exe.volume) == B_OK && m.AddInt64("exe", e.exe.inode) == B_OK &&
		    m.AddInt32("device", int32(e.ref.device)) == B_OK &&
		    m.AddInt64("directory", int64(e.ref.directory)) == B_OK &&
		    m.AddString("name", e.ref.name == nullptr ? "" : e.ref.name) == B_OK &&
		    m.AddData("digest", B_RAW_TYPE, e.digest, sizeof e.digest) == B_OK &&
		    m.AddUInt32("flags", e.flags) == B_OK && m.AddBool("found", e.found) == B_OK &&
		    m.AddBool("spawned", e.spawned) == B_OK && m.AddBool("ended", !e.alive()) == B_OK &&
		    m.AddInt32("rt_share", e.rt_share) == B_OK &&
		    m.AddInt64("launched", e.launched) == B_OK;
		for (const std::string& g : e.grants) {
			good = good && m.AddString("grant", g.c_str()) == B_OK;
		}
		for (const std::string& t : e.file_types) {
			good = good && m.AddString("opens", t.c_str()) == B_OK;
		}
		if (!good || file.AddMessage("team", &m) != B_OK) {
			return B_NO_MEMORY;
		}
	}
	return B_OK;
}

bool Roster::from(const BMessage& file, const uint8 (&boot)[16])
{
	entries_.clear();
	const void* data = nullptr;
	ssize_t size = 0;
	if (file.what != kFileWhat || file.GetInt32("version", 0) != 1 ||
	    file.FindData("boot", B_RAW_TYPE, &data, &size) != B_OK || size != ssize_t(sizeof boot)) {
		return false;
	}
#ifndef KAOS_REGISTRAR_FLAW_ANY_BOOT
	if (__builtin_memcmp(data, boot, sizeof boot) != 0) {
		return false; // its koids are other teams' now
	}
#endif
	BMessage m;
	for (int32 i = 0; file.FindMessage("team", i, &m) == B_OK; i++) {
		Entry e;
		e.id = next_++;
		e.team = kaos_koid_t(m.GetInt64("team", 0));
		e.thread = kaos_koid_t(m.GetInt64("thread", 0));
		e.signature = m.GetString("signature", "");
		e.folder = m.GetString("folder", "");
		e.path = m.GetString("path", "");
		e.exe = {m.GetInt64("exe", 0, 0), m.GetInt64("exe", 1, 0)};
		e.ref = entry_ref(dev_t(m.GetInt32("device", -1)), ino_t(m.GetInt64("directory", 0)),
		                  m.GetString("name", ""));
		e.flags = m.GetUInt32("flags", 0);
		e.found = m.GetBool("found", false);
		e.spawned = m.GetBool("spawned", false);
		e.state = m.GetBool("ended", false) ? State::Ended : State::Started;
		e.rt_share = m.GetInt32("rt_share", 0);
		e.launched = m.GetInt64("launched", 0);
		if (m.FindData("digest", B_RAW_TYPE, &data, &size) == B_OK &&
		    size == ssize_t(sizeof e.digest)) {
			__builtin_memcpy(e.digest, data, sizeof e.digest);
		}
		const char* grant = nullptr;
		for (int32 g = 0; m.FindString("grant", g, &grant) == B_OK; g++) {
			e.grants.emplace_back(grant);
		}
		const char* type = nullptr;
		for (int32 t = 0; m.FindString("opens", t, &type) == B_OK; t++) {
			e.file_types.emplace_back(type);
		}
		if (e.team == 0 || by_team(e.team) != nullptr) {
			entries_.clear();
			return false;
		}
		entries_.push_back(std::move(e));
	}
	return true;
}

// ---- The end of the system (§4.9) ----

namespace {

int phase_of(const Entry& e)
{
	if (e.found && (e.signature == "application/x-vnd.be-trak" ||
	                e.signature == "application/x-vnd.be-tskb")) {
		return 3; // Tracker, Deskbar
	}
	return (e.flags & kBackground) != 0 ? 2 : 1;
}

} // namespace

uint64 Roster::next_to_quit(const std::vector<uint64>& asked, kaos_koid_t but) const
{
	const Entry* best = nullptr;
	for (const Entry* const e : all()) {
		if (e->state != State::Running || (e->flags & kService) != 0 || e->team == but ||
		    std::ranges::find(asked, e->id) != asked.end()) {
			continue;
		}
		if (best == nullptr || phase_of(*e) < phase_of(*best) ||
		    (phase_of(*e) == phase_of(*best) && e->id > best->id)) {
			best = e;
		}
	}
	return best == nullptr ? 0 : best->id;
}

} // namespace kaos::registrar
