// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.2 §4.2, §4.4 to §4.6: from a path to a fid, the floor, the calls with two names, and
// exports.
#include "internal.hpp"

namespace kaos::fsserver {

namespace {

bool utf8(std::string_view s)
{
	for (size_t i = 0; i < s.size();) {
		const auto c = uint8_t(s[i]);
		const size_t n = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : c >> 3 == 30 ? 4 : 0;
		if (n == 0 || n > s.size() - i) {
			return false;
		}
		uint32_t v = n == 1 ? c : c & (0xFFu >> (n + 1));
		for (size_t k = 1; k < n; k++) {
			const auto d = uint8_t(s[i + k]);
			if (d >> 6 != 2) {
				return false;
			}
			v = v << 6 | (d & 0x3Fu);
		}
		static constexpr uint32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
		if (v < least[n] || v > 0x10FFFF || (v >= 0xD800 && v < 0xE000)) {
			return false;
		}
		i += n;
	}
	return true;
}

} // namespace

// A name for a new entry, or one to look for (§6).
int32_t Core::name_status(std::string_view name)
{
	if (name.empty() || name == "." || name == ".." || name.find('/') != std::string_view::npos ||
	    name.find('\0') != std::string_view::npos) {
		return kBadValue;
	}
	if (name.size() > KAOS_FS_NAME_MAX) {
		return kNameTooLong;
	}
	return utf8(name) ? kOk : kIllegalSequence;
}

// Is `node` the floor or below it? A directory has one parent, so this is one lookup a level.
Step Core::beneath(Ino node, Ino floor, bool& yes)
{
	const Ino root = volume_.root();
	for (uint32_t depth = 0; depth < KAOS_FS_PATH_MAX; depth++) {
		if (node == floor) {
			yes = true;
			return {};
		}
		if (node == root) {
			break;
		}
		const Step s = volume_.parent(node, node);
		if (!s.done()) {
			return s;
		}
	}
	yes = false;
	return {};
}

// Would a file that comes from a directory held with `source` have more rights in one held with
// `target`? (§4.4)
bool Core::grows(uint32_t source, uint32_t target)
{
#if defined(KAOS_FS_FLAW_GROW)
	(void)source;
	(void)target;
	return false; // the control: the two are not compared
#else
	constexpr uint32_t kCompared = KAOS_FS_READ | KAOS_FS_WRITE | KAOS_FS_EXECUTE |
	                               KAOS_FS_READ_ATTR | KAOS_FS_WRITE_ATTR | KAOS_FS_EXPORT;
	return (target & kCompared & ~source) != 0 ||
	       ((source & KAOS_FS_APPEND_ONLY) != 0 && (target & KAOS_FS_WRITE) != 0 &&
	        (target & KAOS_FS_APPEND_ONLY) == 0);
#endif
}

struct Core::Walked {
	uint32_t result = KAOS_FS_WALKED_DONE;
	uint64_t word1 = 0;
	Ino node = 0;        // what the new fid is of; 0: none
	bool create = false; // `name` in `node` first; the fid is of what was made
	bool parent = false; // the fid is the directory, and `text` the name in it
	uint32_t mode = 0;   // of `node`
	std::string name, text;
};

Step Core::walk_path(const Fid& start, std::string path, uint32_t flags, uint32_t links, Walked& w)
{
	const Ino root = volume_.root();
	Ino at = start.ino;
	kaos_node_info info{};
	Step s = volume_.stat(at, info);
	if (!s.done()) {
		return s;
	}
	uint32_t mode = info.mode;
	for (size_t pos = 0;;) {
		while (pos < path.size() && path[pos] == '/') {
			pos++;
		}
		if (pos == path.size()) {
			break;
		}
		const size_t stop = std::min(path.find('/', pos), path.size());
		const std::string c = path.substr(pos, stop - pos);
		size_t next = stop;
		while (next < path.size() && path[next] == '/') {
			next++;
		}
		const std::string rest = path.substr(next);
		const bool last = rest.empty();
		pos = next;
		if (c == ".") {
			continue;
		}
		if ((start.rights & KAOS_FS_READ) == 0) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		if (c == "..") {
			if (at == root || (start.floor != 0 && at == start.floor)) {
				w.result = KAOS_FS_WALKED_UP;
				w.text = rest;
				return {};
			}
			Ino up = 0;
			s = volume_.parent(at, up);
			if (!s.done()) {
				return s;
			}
#if !defined(KAOS_FS_FLAW_DOTDOT)
			// Checked each time: a directory can be moved while somebody is in it (§4.4).
			if (start.floor != 0) {
				bool inside = false;
				s = beneath(up, start.floor, inside);
				if (!s.done()) {
					return s;
				}
				if (!inside) {
					return Step::fail(kNotAllowed);
				}
			}
#endif
			at = up;
			mode = KAOS_MODE_DIR;
			continue;
		}
		if (!is_dir(mode)) {
			return Step::fail(kNotADirectory);
		}
		if (const auto mount = covered_.find(at); mount != covered_.end()) {
			// What is in a covered directory cannot be reached.
			w.result = KAOS_FS_WALKED_MOUNT;
			w.word1 = mount->second;
			w.node = at;
			w.text = c;
			if (!rest.empty()) {
				w.text += '/';
				w.text += rest;
			}
			return {};
		}
		if (const int32_t bad = name_status(c); bad != kOk) {
			return Step::fail(bad);
		}
		Ino e = 0;
		s = volume_.lookup(at, c, e);
		if (s.miss()) {
			return s;
		}
		if (!s.done()) {
			if (s.status != kEntryNotFound || !last) {
				return s;
			}
			w.node = at;
			w.mode = mode;
			w.name = c;
			if ((flags & KAOS_FS_WALK_PARENT) != 0) {
				w.result = KAOS_FS_WALKED_NO_ENTRY;
				w.text = c;
				return {};
			}
			if ((flags & (KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR)) != 0) {
				w.create = true;
				return {};
			}
			return s;
		}
		if (last && (flags & KAOS_FS_WALK_PARENT) != 0) {
			w.node = at;
			w.mode = mode;
			w.parent = true;
			w.text = c;
			return {};
		}
		s = volume_.stat(e, info);
		if (!s.done()) {
			return s;
		}
		const bool exclusive = (flags & KAOS_FS_WALK_MAKE_DIR) != 0 ||
		                       (flags & (KAOS_FS_WALK_CREATE | KAOS_FS_WALK_EXCL)) ==
		                           (KAOS_FS_WALK_CREATE | KAOS_FS_WALK_EXCL);
		if (last && exclusive) {
			return Step::fail(kFileExists); // also for a link that leads nowhere
		}
		if (is_link(info.mode) && !(last && (flags & KAOS_FS_WALK_NO_FOLLOW) != 0)) {
			if (++links > KAOS_FS_LINKS_MAX) {
				return Step::fail(kLinkLimit);
			}
			std::string target;
			s = volume_.read_link(e, target);
			if (!s.done()) {
				return s;
			}
			if (!target.empty() && target[0] == '/') {
				// It means something in the client's namespace only.
				w.result = KAOS_FS_WALKED_LINK;
				w.word1 = links;
				w.text = target;
				if (!rest.empty()) {
					w.text += '/';
					w.text += rest;
				}
				return {};
			}
			path = target;
			if (!rest.empty()) {
				path += '/';
				path += rest;
			}
			if (path.size() > KAOS_FS_PATH_MAX) {
				return Step::fail(kNameTooLong);
			}
			pos = 0;
			continue;
		}
		at = e;
		mode = info.mode;
		if (const auto mount = covered_.find(at); mount != covered_.end()) {
			w.result = KAOS_FS_WALKED_MOUNT;
			w.word1 = mount->second;
			w.node = at;
			w.text = rest;
			return {};
		}
	}
	w.node = at;
	w.mode = mode;
	return {};
}

Step Core::walk(uint32_t session, const Request& r, Answer& a)
{
	const Fid* start = fid(session, low(r.word(0)));
	const uint32_t number = high(r.word(0)), flags = low(r.word(1)), mode = low(r.word(2));
	uint32_t rights = high(r.word(1));
	if (start == nullptr) {
		return Step::fail(kFileError);
	}
	if (start->ino == kDead) {
		return Step::fail(kEntryNotFound);
	}
	if (r.text.size() > KAOS_FS_PATH_MAX || flags >= KAOS_FS_WALK_PARENT << 1) {
		return refuse(KAOS_FS_BAD_REQUEST);
	}
	if (!narrow(start->rights, rights)) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	// A fid could be made: asked before anything changes.
	int32_t status = 0;
	if (new_fid(session, number, 0, 0, 0, status) == nullptr) {
		return refuse(uint32_t(status));
	}
	const Fid from = *start; // new_fid() below may not move it, but the volume is asked in between
	Walked w;
	Step s = walk_path(from, std::string(chars(r.text)), flags, high(r.word(2)), w);
	if (!s.done()) {
		return s;
	}
	Ino node = w.node;
	kaos_node_info info{};
	if (w.result == KAOS_FS_WALKED_DONE && w.create) {
		if ((from.rights & KAOS_FS_CREATE) == 0) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		const bool dir = (flags & KAOS_FS_WALK_MAKE_DIR) != 0;
		s = volume_.create(w.node, w.name, (dir ? KAOS_MODE_DIR : KAOS_MODE_FILE) | (mode & 07777),
		                   {}, node);
		if (!s.done()) {
			return s;
		}
		a.words[1] = 1;
		made_entry(w.node, w.name, node);
	} else if (w.result == KAOS_FS_WALKED_DONE && !w.parent) {
		if ((flags & KAOS_FS_WALK_DIRECTORY) != 0 && !is_dir(w.mode)) {
			return Step::fail(kNotADirectory);
		}
		if ((flags & KAOS_FS_WALK_TRUNCATE) != 0 && !is_dir(w.mode)) {
			if ((rights & KAOS_FS_WRITE) == 0 || (rights & KAOS_FS_APPEND_ONLY) != 0) {
				return refuse(KAOS_FS_NOT_ALLOWED);
			}
			if (node_locked(node, from)) {
				return Step::fail(kBusy);
			}
			Live live;
			if (const Step before = live_before(live, node); !before.done()) {
				return before;
			}
			s = volume_.set_stat(node, {.mask = KAOS_FS_SET_SIZE});
			if (!s.done()) {
				return s;
			}
			note_stat(node, KAOS_FS_STAT_SIZE | KAOS_FS_STAT_MODIFICATION_TIME, false);
			live_after(live, node);
		}
	}
	if (w.result == KAOS_FS_WALKED_DONE) {
		// The last question to the volume. After a creation it does not miss: the node is there.
		s = stat(node, rights, info);
		if (!s.done()) {
			return s;
		}
		a.words[1] |= w.parent ? 2u : 0u;
		append(a.bytes, info);
	} else {
		a.words[1] = w.word1;
	}
	if (node != 0 && w.result != KAOS_FS_WALKED_LINK && w.result != KAOS_FS_WALKED_UP) {
		Fid* made = new_fid(session, number, node, from.floor, rights, status);
		if (made != nullptr && a.words[1] == 1 && w.result == KAOS_FS_WALKED_DONE) {
			wrote(*made);
		}
	}
	a.words[0] = w.result | uint64_t{w.text.size()} << 32;
	a.count = 2;
	append(a.bytes, std::string_view(w.text));
	return {};
}

// RENAME: 0: from, to (directory fids); 1: the first name's length, flags; the text: both names.
Step Core::rename(uint32_t session, const Request& r)
{
	Fid* from = fid(session, low(r.word(0)));
	Fid* to = fid(session, high(r.word(0)));
	const std::string_view text = chars(r.text);
	const uint32_t n = low(r.word(1)), flags = high(r.word(1));
	if (from == nullptr || to == nullptr) {
		return Step::fail(kFileError);
	}
	if (from->ino == kDead || to->ino == kDead) {
		return Step::fail(kEntryNotFound);
	}
	if (n > text.size()) {
		return refuse(KAOS_FS_BAD_REQUEST);
	}
	const std::string_view old_name = text.substr(0, n), new_name = text.substr(n);
	constexpr uint32_t kThere = KAOS_FS_RENAME | KAOS_FS_DELETE;
	if ((from->rights & kThere) != kThere || (to->rights & KAOS_FS_CREATE) == 0) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	for (const std::string_view name : {old_name, new_name}) {
		if (const int32_t bad = name_status(name); bad != kOk) {
			return Step::fail(bad);
		}
	}
	if (covered_.contains(from->ino) || covered_.contains(to->ino)) {
		return Step::fail(kBusy);
	}
	Ino node = 0, there = 0;
	Step s = volume_.lookup(from->ino, old_name, node);
	if (!s.done()) {
		return s;
	}
	if (covered_.contains(node)) {
		return Step::fail(kBusy);
	}
	if (grows(from->rights, to->rights)) {
		return Step::fail(kCrossDeviceLink); // programs know what to do then: they copy
	}
	kaos_node_info info{};
	s = volume_.stat(node, info);
	if (!s.done()) {
		return s;
	}
	if (is_dir(info.mode)) {
		bool inside = false;
		s = beneath(to->ino, node, inside);
		if (!s.done()) {
			return s;
		}
		if (inside) {
			return Step::fail(kBadValue); // into itself
		}
	}
	s = volume_.lookup(to->ino, new_name, there);
	if (s.miss()) {
		return s;
	}
	if (s.done()) {
		if (there == node) {
			return {};
		}
		if ((flags & KAOS_FS_RENAME_NO_REPLACE) != 0) {
			return Step::fail(kFileExists);
		}
		if ((to->rights & KAOS_FS_DELETE) == 0) {
			return refuse(KAOS_FS_NOT_ALLOWED);
		}
		if (covered_.contains(there)) {
			return Step::fail(kBusy);
		}
	} else if (s.status != kEntryNotFound) {
		return s;
	}
	// What live queries have of the entry, and of one that it replaces.
	Live live, replaced;
	const bool replaces = there != 0;
	if (const Step before = live_before(live, from->ino, old_name, node); !before.done()) {
		return before;
	}
	if (replaces) {
		if (const Step before = live_before(replaced, to->ino, new_name, there); !before.done()) {
			return before;
		}
	}
	if (is_dir(info.mode) && from->ino != to->ino) {
		if (const Step before = live_edge_before(live, node, from->ino); !before.done()) {
			return before;
		}
	}
	const Ino from_dir = from->ino, to_dir = to->ino;
	s = volume_.rename(from_dir, old_name, to_dir, new_name);
	if (s.done()) {
		wrote(*from);
		wrote(*to);
		if (replaces) {
			note_entry(KAOS_FS_NOTE_REMOVED, to_dir, new_name, there);
			note_gone(there);
			live_after(replaced, there, {});
		}
#if defined(KAOS_NOTICE_FLAW_MOVE_AS_TWO)
		note_entry(KAOS_FS_NOTE_REMOVED, from_dir, old_name, node); // the control
		note_entry(KAOS_FS_NOTE_CREATED, to_dir, new_name, node);
#else
		note_entry(KAOS_FS_NOTE_MOVED, from_dir, new_name, node, to_dir);
#endif
		live_after(live, to_dir, new_name, node);
		live_edge_after(live, to_dir);
	}
	return s;
}

// REMOVE: 0: directory fid, flags; 1: ino or 0; the text: the name.
Step Core::remove(uint32_t session, const Request& r)
{
	Fid* dir = fid(session, low(r.word(0)));
	const std::string_view name = chars(r.text);
	const uint32_t flags = high(r.word(0));
	if (dir == nullptr) {
		return Step::fail(kFileError);
	}
	if (dir->ino == kDead) {
		return Step::fail(kEntryNotFound);
	}
#if !defined(KAOS_FS_FLAW_RIGHTS) // the control: one call that does not check
	if ((dir->rights & KAOS_FS_DELETE) == 0) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
#endif
	if (const int32_t bad = name_status(name); bad != kOk) {
		return Step::fail(bad);
	}
	if (covered_.contains(dir->ino)) {
		return Step::fail(kBusy);
	}
	Ino node = 0;
	Step s = volume_.lookup(dir->ino, name, node);
	if (!s.done()) {
		return s;
	}
	if (r.word(1) != 0 && r.word(1) != node) {
		return Step::fail(kEntryNotFound); // another node has the name now
	}
	if (covered_.contains(node)) {
		return Step::fail(kBusy);
	}
	if ((flags & (KAOS_FS_REMOVE_ONLY_DIR | KAOS_FS_REMOVE_NO_DIR)) != 0) {
		kaos_node_info info{};
		s = volume_.stat(node, info);
		if (!s.done()) {
			return s;
		}
		if ((flags & KAOS_FS_REMOVE_ONLY_DIR) != 0 && !is_dir(info.mode)) {
			return Step::fail(kNotADirectory);
		}
		if ((flags & KAOS_FS_REMOVE_NO_DIR) != 0 && is_dir(info.mode)) {
			return Step::fail(kIsADirectory);
		}
	}
	Live live;
	if (const Step before = live_before(live, dir->ino, name, node); !before.done()) {
		return before;
	}
	const Ino in = dir->ino;
	s = volume_.remove(in, name);
	if (s.done()) {
		wrote(*dir);
		note_entry(KAOS_FS_NOTE_REMOVED, in, name, node);
		note_gone(node);
		live_after(live, node, {});
		live_removed(node);
	}
	return s;
}

// LINK: 0: fid, directory fid; the text: the name.
Step Core::link(uint32_t session, const Request& r)
{
	const Fid* file = fid(session, low(r.word(0)));
	Fid* dir = fid(session, high(r.word(0)));
	const std::string_view name = chars(r.text);
	if (file == nullptr || dir == nullptr) {
		return Step::fail(kFileError);
	}
	if (file->ino == kDead || dir->ino == kDead) {
		return Step::fail(kEntryNotFound);
	}
	if ((dir->rights & KAOS_FS_CREATE) == 0 || (file->rights & KAOS_FS_EXPORT) == 0) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	if (const int32_t bad = name_status(name); bad != kOk) {
		return Step::fail(bad);
	}
	if (covered_.contains(dir->ino)) {
		return Step::fail(kBusy);
	}
	if (grows(file->rights, dir->rights)) {
		return Step::fail(kCrossDeviceLink);
	}
	kaos_node_info info{};
	Step s = volume_.stat(file->ino, info);
	if (!s.done()) {
		return s;
	}
	if (is_dir(info.mode)) {
		return Step::fail(kIsADirectory);
	}
	s = volume_.link(dir->ino, name, file->ino);
	if (s.done()) {
		wrote(*dir);
		made_entry(dir->ino, name, file->ino);
	}
	return s;
}

// EXPORT: 0: fid, rights; 1: flags; the text: a name, with ENTRY.
Step Core::export_fid(uint32_t session, const kaos_fs_state_session& state, const Request& r,
                      Answer& a)
{
	const Fid* f = fid(session, low(r.word(0)));
	uint32_t rights = high(r.word(0));
	const bool entry = (r.word(1) & KAOS_FS_EXPORT_ENTRY) != 0;
	const std::string_view name = chars(r.text);
	if (f == nullptr) {
		return Step::fail(kFileError);
	}
	if (f->ino == kDead) {
		return Step::fail(kEntryNotFound);
	}
	if ((f->rights & KAOS_FS_EXPORT) == 0 || !narrow(f->rights, rights)) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	kaos_node_info info{};
	const Step s = volume_.stat(f->ino, info);
	if (!s.done()) {
		return s;
	}
	if (entry) {
		if (!is_dir(info.mode)) {
			return Step::fail(kNotADirectory);
		}
		if (const int32_t bad = name_status(name); bad != kOk) {
			return Step::fail(bad);
		}
		if (free_names_.empty()) {
			return refuse(KAOS_FS_NO_MEMORY);
		}
	}
	const Ino node = f->ino, floor = f->floor;
	int32_t status = 0;
	Export* e = new_export(session, status);
	if (e == nullptr) {
		return refuse(uint32_t(status));
	}
	e->ino = node;
	e->rights = rights;
	if (entry) {
		e->kind = 1;
		e->name = free_names_.back();
		free_names_.pop_back();
		e->name_length = uint8_t(name.size());
		std::memcpy(names_ + size_t{e->name} * KAOS_FS_STATE_NAME_SIZE, name.data(), name.size());
	} else {
		// Whatever is reached from a directory's export has that directory as its floor. A file's
		// floor is the file.
		const bool free = floor == 0 && (state.flags & kSessionSystem) != 0 && is_dir(info.mode);
		e->floor = free ? 0 : node;
		keep(node);
	}
	a.words[0] = rights;
	a.count = 1;
	a.mint = kExportBadge | uint64_t{e->serial} << 16 | uint64_t(e - exports_);
	return {};
}

// REDEEM: 0: new fid, rights (0: all it has); 1: bit 0: make the file if the name is gone, the
// mode above it. The badge.
Step Core::redeem(uint32_t session, const Request& r, Answer& a)
{
#if defined(KAOS_FS_FLAW_FOREIGN)
	const Export* e = export_of(r.given); // the control: any endpoint's badge with that value
#else
	const Export* e = r.own_badge ? export_of(r.given) : nullptr;
#endif
	if (e == nullptr) {
		return Step::fail(kBadValue);
	}
	if (e->ino == kDead) {
		return Step::fail(kEntryNotFound);
	}
	uint32_t rights = high(r.word(0)) != 0 ? high(r.word(0)) : e->rights;
	if (!narrow(e->rights, rights)) {
		return refuse(KAOS_FS_NOT_ALLOWED);
	}
	int32_t status = 0;
	if (new_fid(session, low(r.word(0)), 0, 0, 0, status) == nullptr) {
		return refuse(uint32_t(status));
	}
	Ino node = e->ino, floor = e->floor;
	if (e->kind == 1) {
		// A name: looked up now, and a link at it is not followed (§4.6).
		const std::string name(name_of(*e));
		const Ino directory = e->ino;
		const bool may_make = (e->rights & KAOS_FS_CREATE) != 0 && (r.word(1) & 1) != 0;
		Step s = volume_.lookup(directory, name, node);
		if (s.miss()) {
			return s;
		}
		if (!s.done()) {
			if (s.status != kEntryNotFound || !may_make) {
				return s;
			}
			s = volume_.create(directory, name, KAOS_MODE_FILE | (high(r.word(1)) & 07777), {},
			                   node);
			if (!s.done()) {
				return s;
			}
			made_entry(directory, name, node);
		}
		floor = node;
	} else {
		kaos_node_info is{};
		if (const Step s = volume_.stat(node, is); !s.done()) {
			return s.miss() ? s : Step::fail(kEntryNotFound);
		}
	}
	kaos_node_info info{};
	const Step s = stat(node, rights, info);
	if (!s.done()) {
		return s;
	}
	new_fid(session, low(r.word(0)), node, floor, rights, status);
	a.words[0] = rights;
	a.count = 1;
	append(a.bytes, info);
	return {};
}

// DESCRIBE, and the vfs's IDENTIFY: 0: kind, rights; 1: ino; 2: the directory's ino, or 0; 3,
// IDENTIFY only: whether it has a floor. Then the name.
Step Core::describe(const Request& r, Answer& a, bool floor_too)
{
	const Export* e = r.own_badge ? export_of(r.given) : nullptr;
	if (e == nullptr) {
		return Step::fail(kBadValue);
	}
	if (e->ino == kDead) {
		return Step::fail(kEntryNotFound);
	}
	a.words[0] = e->kind | uint64_t{e->rights} << 32;
	a.count = floor_too ? 4 : 3;
	if (e->kind == 1) {
		Ino node = 0;
		const Step s = volume_.lookup(e->ino, name_of(*e), node);
		if (s.miss()) {
			return s;
		}
		a.words[1] = s.done() ? node : 0;
		a.words[2] = e->ino;
		append(a.bytes, name_of(*e));
	} else {
		a.words[1] = e->ino;
		a.words[3] = e->floor != 0 ? 1 : 0;
	}
	return {};
}

// PATH: the names from the floor down to the fid's node. 0: length; 1: 1 if it was cut.
Step Core::path(const Fid& f, Answer& a)
{
	const Ino root = volume_.root();
	std::string whole;
	bool cut = false;
	for (Ino node = f.ino; node != root && node != f.floor;) {
		Ino directory = 0;
		std::string name;
		const Step s = volume_.name_of(node, directory, name);
		if (!s.done()) {
			return s;
		}
		if (whole.size() + name.size() + 1 > KAOS_FS_INLINE - 16) {
			cut = true; // the end of the path is what is told
			break;
		}
		whole.insert(0, "/" + name);
		node = directory;
	}
	if (!whole.empty()) {
		whole.erase(0, 1);
	}
	a.words[0] = whole.size();
	a.words[1] = cut ? 1 : 0;
	a.count = 2;
	append(a.bytes, std::string_view(whole));
	return {};
}

} // namespace kaos::fsserver
