// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "cache.hpp"

#include <algorithm>
#include <cstring>

namespace kaos::loader {

namespace {
#if defined(KAOS_LOADER_FLAW_NO_KEYS)
bool known(bool /*found*/)
{
	return false; // the control: each team has an image of its own
}
#else
bool known(bool found)
{
	return found;
}
#endif
} // namespace

size_t Cache::ContentHash::operator()(const Hash& h) const
{
	size_t some = 0;
	std::memcpy(&some, h.data(), sizeof some);
	return some;
}

// ---- Sessions ----

Cache::Session& Cache::open(uint64_t key, uint32_t flags, uint64_t team, uint64_t family)
{
	Session& s = sessions_[key];
	s.flags = flags;
	s.team = team;
	s.family = family;
	if (family != 0) {
		families_[family].push_back(key);
	}
	return s;
}

Cache::Session* Cache::find(uint64_t key)
{
	const auto it = sessions_.find(key);
	return it != sessions_.end() ? &it->second : nullptr;
}

uint64_t Cache::family_of(uint64_t key)
{
	Session* const s = find(key);
	if (s != nullptr && s->family == 0) {
		s->family = key;
		families_[key].push_back(key);
	}
	return s != nullptr ? s->family : 0;
}

void Cache::gone(uint64_t key)
{
	const auto it = sessions_.find(key);
	if (it == sessions_.end()) {
		return;
	}
	const Session s = std::move(it->second);
	sessions_.erase(it);
	if (const auto f = families_.find(s.family); f != families_.end()) {
		std::erase(f->second, key);
		if (f->second.empty()) {
			families_.erase(f);
		}
	}
	for (const auto& [id, count] : s.uses) {
		Entry& e = *entries_.at(id);
		e.sessions--;
		left(e);
	}
	trim();
}

// ---- Images ----

Entry* Cache::by_file(FileKey file, uint64_t version, Hash* digest, Resources* rsrc)
{
	const auto it = files_.find(file);
	if (!known(it != files_.end()) || it->second.version != version ||
	    (digest != nullptr && !it->second.has_digest) ||
	    (rsrc != nullptr && !it->second.has_rsrc)) {
		return nullptr;
	}
	if (rsrc != nullptr) {
		*rsrc = it->second.rsrc;
	}
	if (digest != nullptr) {
		*digest = it->second.digest;
	}
	return it->second.entry;
}

Entry* Cache::by_content(const Hash& content)
{
	const auto it = contents_.find(content);
	return known(it != contents_.end()) ? it->second : nullptr;
}

Entry& Cache::add(const Image& image, uint64_t bytes, const Hash& content)
{
	auto made = std::make_unique<Entry>();
	Entry& e = *made;
	e.image = image;
	e.image.id = next_id_++;
	e.bytes = bytes;
	e.content = content;
	entries_.emplace(e.image.id, std::move(made));
	contents_[content] = &e;
	left(e); // nobody uses it yet
	return e;
}

// `bytes` may be a number below 0.
void Cache::grow(Entry& e, uint64_t bytes)
{
	e.bytes += bytes;
	idle_bytes_ += e.idle ? bytes : 0;
}

void Cache::drop_rsrc(File& f)
{
	if (f.rsrc.memory != 0) {
		dead_.push_back(f.rsrc.memory);
		grow(*f.entry, -f.rsrc.size);
	}
	f.rsrc = {};
	f.has_rsrc = false;
}

Cache::Files::iterator Cache::erase(Files::iterator it)
{
	drop_rsrc(it->second);
	return files_.erase(it);
}

void Cache::forget(FileKey file, const Entry& e)
{
	if (const auto it = files_.find(file); it != files_.end() && it->second.entry == &e) {
		erase(it);
	}
}

void Cache::identify(FileKey file, uint64_t version, Entry& e, const Hash* digest,
                     const Resources* rsrc)
{
	if (const auto it = files_.find(file); it != files_.end() && it->second.entry != &e) {
		std::erase(it->second.entry->files, file);
		erase(it);
	}
	if (!files_.contains(file)) {
		if (e.files.size() >= kFilesOfImage) { // the first of them is read again if need be
			erase(files_.find(e.files.front()));
			e.files.erase(e.files.begin());
		}
		e.files.push_back(file);
	}
	File& to = files_[file];
	const bool same = to.entry == &e && to.version == version, keeps = same && to.has_digest;
	to.entry = &e;
	to.version = version;
	if (!same || rsrc != nullptr) {
		drop_rsrc(to);
	}
	if (rsrc != nullptr) {
		to.rsrc = *rsrc;
		to.has_rsrc = true;
		grow(e, rsrc->memory != 0 ? rsrc->size : 0);
	}
	if (digest != nullptr) {
		to.digest = *digest;
	}
	to.has_digest = digest != nullptr || keeps;
}

void Cache::forget_volume(uint64_t volume)
{
	for (auto it = files_.begin(); it != files_.end();) {
		if (it->first.volume == volume) {
			std::erase(it->second.entry->files, it->first);
			it = erase(it);
		} else {
			++it;
		}
	}
}

// An image counts with each session that uses it, at its size over the number of them: who uses
// what all use has next to nothing.
Cache::Share Cache::share_of(const Session& s) const
{
	Share sum{.bytes = 0, .images = s.uses.size()};
	for (const auto& [id, count] : s.uses) {
		const Entry& e = *entries_.at(id);
#if defined(KAOS_LOADER_FLAW_WHOLE_SHARE)
		sum.bytes += e.bytes;
#else
		sum.bytes += e.bytes / e.sessions;
#endif
	}
	return sum;
}

bool Cache::use(uint64_t session, Entry& e)
{
	Session* const s = find(session);
	if (s == nullptr) {
		return true; // who asked has died; the image stays for a while
	}
	if (const auto it = s->uses.find(e.image.id); it != s->uses.end()) {
		it->second++;
		return true;
	}
	s->uses.emplace(e.image.id, 1);
	e.sessions++;
	const Share own = share_of(*s);
	bool good = own.bytes <= limits_.text && own.images <= limits_.images;
	if (good && s->family != 0) {
		Share all;
		for (const uint64_t key : families_.at(s->family)) {
			const Share one = share_of(sessions_.at(key));
			all.bytes += one.bytes;
			all.images += one.images;
		}
		good = all.bytes <= limits_.text * kFamilyShares &&
		       all.images <= limits_.images * kFamilyShares;
	}
	if (!good) {
		s->uses.erase(e.image.id);
		e.sessions--;
		left(e);
		return false;
	}
#if !defined(KAOS_LOADER_FLAW_EVICT_USED) // the control: it goes though a team uses it
	busy(e);
#endif
	return true;
}

Entry* Cache::used_by(uint64_t session, uint64_t id)
{
	const Session* const s = find(session);
	return s != nullptr && s->uses.contains(id) ? entries_.at(id).get() : nullptr;
}

void Cache::release(uint64_t session, uint64_t id)
{
	Session* const s = find(session);
	if (s == nullptr) {
		return;
	}
	const auto it = s->uses.find(id);
	if (it == s->uses.end() || --it->second != 0) {
		return;
	}
	s->uses.erase(it);
	Entry& e = *entries_.at(id);
	e.sessions--;
	left(e);
	trim();
}

void Cache::unpin(Entry& e)
{
	e.pins--;
	left(e);
	trim();
}

void Cache::busy(Entry& e)
{
	if (e.idle) {
		idle_.erase(e.idle_at);
		idle_bytes_ -= e.bytes;
		e.idle = false;
	}
}

void Cache::left(Entry& e)
{
	if (e.sessions == 0 && !e.idle) {
		e.idle_at = idle_.insert(idle_.end(), &e);
		idle_bytes_ += e.bytes;
		e.idle = true;
	}
}

// The longest unused first. One whose answer is on its way stays until that has left.
void Cache::trim(uint64_t most)
{
	for (auto it = idle_.begin(); it != idle_.end() && idle_bytes_ > most;) {
		Entry& e = **it++;
		if (e.pins == 0) {
			drop(e);
		}
	}
}

void Cache::drop(Entry& e)
{
	busy(e);
	for (const kaos_handle_t h : {e.image.text, e.image.image, e.image.rsrc}) {
		if (h != 0) {
			dead_.push_back(h);
		}
	}
	for (const FileKey& file : e.files) {
		forget(file, e);
	}
	if (const auto it = contents_.find(e.content); it != contents_.end() && it->second == &e) {
		contents_.erase(it);
	}
#if defined(KAOS_LOADER_FLAW_EVICT_USED)
	for (auto& [key, s] : sessions_) {
		s.uses.erase(e.image.id);
	}
#endif
	entries_.erase(e.image.id);
}

} // namespace kaos::loader
