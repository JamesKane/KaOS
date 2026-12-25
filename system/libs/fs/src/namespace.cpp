// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/structs.h>
#include <kaos/fs/namespace.hpp>

namespace kaos::fs {

using service::Hold;

namespace {

constexpr status_t kGeneral = INT32_MIN, kStorage = kGeneral + 0x6000;
constexpr status_t kNoMemory = kGeneral + 0, kIoError = kGeneral + 1, kBadValue = kGeneral + 5,
                   kBusy = kGeneral + 14, kNotAllowed = kGeneral + 15,
                   kEntryNotFound = kStorage + 3, kNameTooLong = kStorage + 4,
                   kLinkLimit = kStorage + 12, kNoMoreFds = kStorage + 10;
constexpr uint32_t kCrossRights = uint32_t{KAOS_FS_READ} | KAOS_FS_EXPORT;

} // namespace

Namespace::~Namespace()
{
	for (uint32_t i = 0; i < mount_count_; i++) {
		service::close(mounts_[i].exported);
	}
}

status_t Namespace::vfs_call(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps,
                             uint32_t& count, uint32_t& got) const
{
	const uint64_t until = patience != 0 ? service::now(*me.support) + patience : 0;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, vfs_, tag, kaos_meta(words, caps), until, 0);
	count = got = 0;
	if (r.status != KAOS_OK) {
		return r.status == KAOS_CANCELED ? kBusy : kIoError;
	}
	got = kaos_meta_recv_caps(r.r2);
	count = kaos_meta_words(r.r2) - got;
	const status_t s = status_of_reply(r.r1, count != 0 ? me.words[0] : 0);
	if (s != 0) {
		for (uint32_t i = 0; i < got; i++) {
			kaos_handle_t h = me.words[count + i];
			service::close(h);
		}
		got = 0;
	}
	return s;
}

status_t Namespace::volumes(const Caller& me, uint64_t cursor, uint64_t& next, kaos_fs_info& out)
{
	const Hold hold(lock_);
	uint32_t count = 0, got = 0;
	next = 0;
	me.words[0] = cursor;
	if (const status_t s = vfs_call(me, KAOS_VFS_VOLUMES, 1, 0, count, got); s != 0) {
		return s;
	}
	constexpr uint32_t kWords = 3 + (sizeof(kaos_fs_info) + 7) / 8;
	if (count < kWords) {
		return kIoError;
	}
	next = me.words[0];
	__builtin_memcpy(&out, &me.words[3], sizeof out);
	out.volume_name[sizeof out.volume_name - 1] = 0;
	out.fs_name[sizeof out.fs_name - 1] = 0;
	return 0;
}

// The slot of a volume; CONNECT at its first use.
Namespace::Volume* Namespace::volume(const Caller& me, uint32_t id)
{
	Volume* free = nullptr;
	for (Volume& v : volumes_) {
		if (v.id == id) {
			return &v;
		}
		free = free == nullptr && v.id == 0 ? &v : free;
	}
	refused_ = kBadValue;
	if (free == nullptr || id == 0) {
		return nullptr;
	}
	uint32_t count = 0, got = 0;
	me.words[0] = id;
	if (const status_t s = vfs_call(me, KAOS_VFS_CONNECT, 1, 0, count, got); s != 0 || got != 1) {
		refused_ = s != 0 ? s : kIoError;
		return nullptr;
	}
	free->session.adopt(me.words[count]);
	free->session.patience = patience;
	free->id = id;
	for (uint64_t& w : free->used) {
		w = 0;
	}
	return free;
}

Session* Namespace::session(const Caller& me, uint32_t id)
{
	const Hold hold(lock_);
	Volume* v = volume(me, id);
	return v != nullptr ? &v->session : nullptr;
}

bool Namespace::take(Volume& v, uint32_t& number) const
{
	constexpr uint32_t kProgram = (KAOS_FS_FIDS_PER_SESSION - KAOS_FS_FIDS_RUNTIME_LOADER) / 64;
	const bool program = whose_ == Numbers::Program;
	const uint32_t end = program ? kProgram : KAOS_FS_FIDS_PER_SESSION / 64;
	for (uint32_t w = program ? 0 : kProgram; w < end; w++) {
		if (v.used[w] != ~uint64_t{0}) {
			const auto bit = uint32_t(__builtin_ctzll(~v.used[w]));
			v.used[w] |= uint64_t{1} << bit;
			number = w * 64 + bit;
			return true;
		}
	}
	return false;
}

status_t Namespace::take_number(const Caller& me, uint32_t id, uint32_t& number)
{
	const Hold hold(lock_);
	Volume* v = volume(me, id);
	return v == nullptr ? refused_ : take(*v, number) ? 0 : kNoMoreFds;
}

void Namespace::give_number(uint32_t id, uint32_t number)
{
	const Hold hold(lock_);
	for (Volume& v : volumes_) {
		if (v.id == id && id != 0 && number < KAOS_FS_FIDS_PER_SESSION) {
			v.used[number / 64] &= ~(uint64_t{1} << (number % 64));
		}
	}
}

uint32_t Namespace::next_number(uint32_t id, uint32_t after)
{
	const Hold hold(lock_);
	for (const Volume& v : volumes_) {
		for (uint32_t n = after + 1; v.id == id && id != 0 && n < KAOS_FS_FIDS_PER_SESSION; n++) {
			if ((v.used[n / 64] >> (n % 64) & 1) != 0) {
				return n;
			}
		}
	}
	return 0;
}

bool Namespace::mount_export(uint32_t n, Export& out)
{
	const Hold hold(lock_);
	if (n >= mount_count_) {
		return false;
	}
	const Mount& m = mounts_[n]; // it stays as it is
	out = {.path = m.path_size == 0 ? "/" : m.path,
	       .volume = m.volume,
	       .rights = m.rights,
	       .directory = m.exported};
	return true;
}

status_t Namespace::add_mount(std::string_view path, uint32_t volume_id, kaos_handle_t exported,
                              uint32_t rights)
{
	const Hold hold(lock_);
	if (mount_count_ == kMountsMax || path.empty() || path[0] != '/' ||
	    path.size() >= sizeof mounts_[0].path) {
		service::close(exported);
		return mount_count_ == kMountsMax ? kNoMemory : kBadValue;
	}
	Mount& m = mounts_[mount_count_++];
	m = {};
	m.path_size = path.size() == 1 ? 0 : uint32_t(path.size()); // the root is a prefix of all
	__builtin_memcpy(m.path, path.data(), m.path_size);
	m.volume = volume_id;
	m.rights = rights;
	m.exported = exported;
	return 0;
}

status_t Namespace::load(const Caller& me)
{
	for (uint64_t cursor = 0;;) {
		uint32_t count = 0, got = 0;
		me.words[0] = cursor;
		const status_t s = vfs_call(me, KAOS_VFS_NAMESPACE, 1, 0, count, got);
		if (s != 0) {
			return cursor != 0 && s == kEntryNotFound ? 0 : s;
		}
		const uint64_t size = count >= 4 ? me.words[3] : ~uint64_t{0};
		if (got != 1 || size > (uint64_t{count} - 4) * 8) {
			for (uint32_t i = 0; i < got; i++) {
				kaos_handle_t h = me.words[count + i];
				service::close(h);
			}
			return kIoError;
		}
		const uint64_t next = me.words[0];
		const auto rights = uint32_t(me.words[1]), id = uint32_t(me.words[2]);
		const kaos_handle_t exported = me.words[count];
		char path[256];
		if (size >= sizeof path) {
			kaos_handle_t h = exported;
			service::close(h);
			return kNameTooLong;
		}
		__builtin_memcpy(path, &me.words[4], size);
		if (const status_t added = add_mount({path, size}, id, exported, rights); added != 0) {
			return added;
		}
		if (next == 0) {
			return 0;
		}
		cursor = next;
	}
}

status_t Namespace::redeem(const Caller& me, kaos_handle_t exported, uint32_t to_volume, Fid& out)
{
	Volume* v = volume(me, to_volume);
	uint32_t number = 0;
	if (v == nullptr || !take(*v, number)) {
		return v == nullptr ? refused_ : kNoMoreFds;
	}
	const status_t s = v->session.redeem(me, exported, number, 0, false, nullptr);
	if (s != 0) {
		v->used[number / 64] &= ~(uint64_t{1} << (number % 64));
		return s;
	}
	out = {.volume = to_volume, .number = number};
	return 0;
}

const Namespace::Crossed* Namespace::crossed(uint32_t from, uint32_t mount) const
{
	for (uint32_t i = 0; i < crossed_count_; i++) {
		if (crossed_[i].from == from && crossed_[i].mount == mount) {
			return &crossed_[i];
		}
	}
	return nullptr;
}

// `covered` is the fid of a covered directory, which this closes. The proof for the vfs is an
// export of it; a fid without that right is walked to once more, with it.
status_t Namespace::cross(const Caller& me, Fid covered, uint32_t mount, bool can_export,
                          std::string_view again, Fid from, uint32_t links, Fid& out)
{
	Volume* v = volume(me, covered.volume);
	if (v == nullptr) {
		return refused_;
	}
	if (const Crossed* known = crossed(covered.volume, mount); known != nullptr) {
		(void)v->session.close(me, covered.number);
		v->used[covered.number / 64] &= ~(uint64_t{1} << (covered.number % 64));
		out = known->to;
		return 0;
	}
	if (!can_export) {
		(void)v->session.close(me, covered.number);
		Walked w;
		const status_t s =
		    v->session.walk(me, from.number, again, covered.number, kCrossRights, 0, 0, links, w);
		if (s != 0 || w.result != KAOS_FS_WALKED_MOUNT || w.mount != mount) {
			if (s == 0 && w.result != KAOS_FS_WALKED_LINK && w.result != KAOS_FS_WALKED_UP) {
				(void)v->session.close(me, covered.number);
			}
			v->used[covered.number / 64] &= ~(uint64_t{1} << (covered.number % 64));
			return s != 0 ? s : kBusy; // the mounts changed meanwhile
		}
	}
	kaos_handle_t proof = 0;
	status_t s = v->session.export_node(me, covered.number, KAOS_FS_READ, proof);
	(void)v->session.close(me, covered.number);
	v->used[covered.number / 64] &= ~(uint64_t{1} << (covered.number % 64));
	if (s != 0) {
		return s;
	}
	uint32_t count = 0, got = 0;
	me.words[0] = mount;
	me.words[1] = proof;
	s = vfs_call(me, KAOS_VFS_CROSS, 2, 1, count, got);
	service::close(proof); // the vfs had its own
	if (s != 0) {
		return s;
	}
	if (got != 1 || count < 1) {
		return kIoError;
	}
	const auto there = uint32_t(me.words[0]);
	kaos_handle_t exported = me.words[count];
	s = redeem(me, exported, there, out);
	service::close(exported);
	if (s == 0 && crossed_count_ < kCrossedMax) {
		crossed_[crossed_count_++] = {.from = covered.volume, .mount = mount, .to = out};
	} // else it is asked for again the next time, and the fid stays: a few are lost
	return s;
}

// The directory that volume `of` covers, or one more of them. kEntryNotFound: nothing is above it,
// or not so many.
status_t Namespace::above(const Caller& me, uint32_t of, Fid& out, uint32_t nth)
{
	const uint32_t mount = nth == 0 ? 0 : kAbove | nth;
	if (const Crossed* known = crossed(of, mount); known != nullptr) {
		out = known->to;
		return out ? 0 : kEntryNotFound;
	}
	uint32_t count = 0, got = 0;
	me.words[0] = of;
	me.words[1] = nth;
	status_t s = vfs_call(me, KAOS_VFS_UP, nth == 0 ? 1 : 2, 0, count, got);
	out = {};
	if (s == 0) {
		if (got != 1 || count < 1) {
			return kIoError;
		}
		const auto cover = uint32_t(me.words[0]);
		kaos_handle_t exported = me.words[count];
		s = redeem(me, exported, cover, out);
		service::close(exported);
	}
	if (s == kNotAllowed) {
		s = kEntryNotFound; // a confined program's: above its mounts there is only its namespace
	}
	if ((s == 0 || (s == kEntryNotFound && nth == 0)) && crossed_count_ < kCrossedMax) {
		crossed_[crossed_count_++] = {.from = of, .mount = mount, .to = out};
	}
	return s;
}

status_t Namespace::open(const Caller& me, std::string_view path, uint32_t flags, uint32_t rights,
                         uint32_t mode, Fid& out, kaos_node_info* info)
{
	if (path.empty() || path[0] != '/') {
		out = {};
		return kBadValue;
	}
	return open_at(me, {}, path, flags, rights, mode, out, info);
}

bool Namespace::mount_path(uint32_t n, std::string_view& path) const
{
	if (n >= mount_count_) {
		return false;
	}
	path = {mounts_[n].path, mounts_[n].path_size};
	return true;
}

status_t Namespace::open_at(const Caller& me, Fid from, std::string_view path, uint32_t flags,
                            uint32_t rights, uint32_t mode, Fid& out, kaos_node_info* info,
                            Unmounted* unmounted)
{
	if (unmounted != nullptr) {
		unmounted->size = 0;
	}
	bool up = false;
	const status_t s = walk(me, from, path, flags, rights, mode, out, info, unmounted, up);
	if (!up) {
		return s;
	}
	// Above the mount through which `from` is reached there is only the namespace.
	char whole[KAOS_FS_PATH_MAX + 1];
	size_t size = 0;
	if (const status_t st = path_of(me, from, whole, size); st != 0) {
		return st;
	}
	if (size + 1 + path.size() > KAOS_FS_PATH_MAX) {
		return kNameTooLong;
	}
	whole[size++] = '/';
	__builtin_memcpy(whole + size, path.data(), path.size());
	return walk(me, {}, {whole, size + path.size()}, flags, rights, mode, out, info, unmounted, up);
}

status_t Namespace::walk(const Caller& me, Fid from, std::string_view path, uint32_t flags,
                         uint32_t rights, uint32_t mode, Fid& out, kaos_node_info* info,
                         Unmounted* unmounted, bool& up)
{
	out = {};
	up = false;
	const bool absolute = !path.empty() && path[0] == '/';
	if ((!absolute && !from) || path.size() > KAOS_FS_PATH_MAX) {
		return path.size() > KAOS_FS_PATH_MAX ? kNameTooLong : kBadValue;
	}
	const Hold hold(lock_);
	const bool most = (flags & kOpenMost) != 0;
	flags &= ~kOpenMost;
	char text[KAOS_FS_PATH_MAX + 4];
	if (!path.empty()) {
		__builtin_memcpy(text, path.data(), path.size());
	}
	size_t size = path.size();
	uint32_t links = 0;
	Walked w;
	// The servers count the links. A path has no more `..` than this.
	for (uint32_t restart = 0; restart <= KAOS_FS_PATH_MAX; restart++) {
		// From the directory that was given, the first time. After a link the text is absolute.
		const bool relative = restart == 0 && !absolute;
		// The mount with the longest path that begins this one.
		Mount* m = nullptr;
		const std::string_view whole(text, relative ? 0 : size);
		for (uint32_t i = 0; i < mount_count_; i++) {
			Mount& each = mounts_[i];
			const std::string_view prefix(each.path, each.path_size);
			if (whole.substr(0, prefix.size()) == prefix &&
			    (whole.size() == prefix.size() || whole[prefix.size()] == '/') &&
			    (m == nullptr || each.path_size >= m->path_size)) {
				m = &each;
			}
		}
		if (m == nullptr && !relative) {
			if (unmounted != nullptr) {
				unmounted->size = uint32_t(size);
				__builtin_memcpy(unmounted->text, text, size);
			}
			return kEntryNotFound;
		}
		if (!relative && !m->root) {
			if (const status_t s = redeem(me, m->exported, m->volume, m->root); s != 0) {
				return s;
			}
		}
		Fid at = relative ? from : m->root;
		size_t begin = relative ? 0 : m->path_size;
		bool again = false;
		for (uint32_t hop = 0; hop < kHopsMax && !again; hop++) {
			Volume* v = volume(me, at.volume);
			uint32_t number = 0;
			if (v == nullptr || !take(*v, number)) {
				return v == nullptr ? refused_ : kNoMoreFds;
			}
			const auto give = [&] { v->used[number / 64] &= ~(uint64_t{1} << (number % 64)); };
			const std::string_view rest(text + begin, size - begin);
			uint32_t ask = rights;
			if (most) {
				kaos_node_info here{};
				if (const status_t st = v->session.stat(me, at.number, here); st != 0) {
					give();
					return st;
				}
				ask &= here.rights | KAOS_FS_APPEND_ONLY;
			}
			const status_t s =
			    v->session.walk(me, at.number, rest, number, ask, flags, mode, links, w);
			if (s != 0) {
				give();
				return s;
			}
			switch (w.result) {
			case KAOS_FS_WALKED_DONE:
				out = {.volume = at.volume, .number = number};
				if (info != nullptr) {
					*info = w.info;
				}
				return 0;
			case KAOS_FS_WALKED_NO_ENTRY:
				(void)v->session.close(me, number);
				give();
				return kEntryNotFound;
			case KAOS_FS_WALKED_LINK:
				// It means something in this team's namespace: from the start, with its text.
				give();
				links = w.links;
				__builtin_memcpy(text, w.text, w.text_size);
				size = w.text_size;
				if (size == 0 || text[0] != '/') {
					return kIoError;
				}
				again = true;
				break;
			case KAOS_FS_WALKED_MOUNT: {
				Fid there;
				// `rest` is still what was sent: the walk is repeated with it if it must be.
				const status_t c =
				    cross(me, {.volume = at.volume, .number = number}, uint32_t(w.mount),
					      (rights & KAOS_FS_EXPORT) != 0, rest, at, links, there);
				if (c != 0) {
					return c;
				}
				at = there;
				__builtin_memcpy(text, w.text, w.text_size);
				size = w.text_size;
				begin = 0;
				break;
			}
			case KAOS_FS_WALKED_UP: {
				give();
				Fid cover;
				const status_t u = above(me, at.volume, cover);
				if (u != 0 && u != kEntryNotFound) {
					return u;
				}
#if !defined(KAOS_FS_FLAW_UP_STAYS)
				if (u != 0 && relative) {
					up = true;
					return u;
				}
				if (u != 0 && m->path_size != 0) {
					// The mount covers no directory: its own path has the one above.
					size_t n = m->path_size;
					while (m->path[n - 1] != '/') {
						n--;
					}
					if (w.text_size + n > KAOS_FS_PATH_MAX) {
						return kNameTooLong;
					}
					__builtin_memcpy(text, m->path, n);
					__builtin_memcpy(text + n, w.text, w.text_size);
					size = n + w.text_size;
					again = true;
					break;
				}
#endif
				// Above the root there is the root. Else `..` is asked of the directory that
				// this volume covers.
				size_t n = 0;
				if (u == 0) {
					at = cover;
					text[n++] = '.';
					text[n++] = '.';
					text[n++] = '/';
				}
				if (w.text_size + n > KAOS_FS_PATH_MAX) {
					return kNameTooLong;
				}
				__builtin_memcpy(text + n, w.text, w.text_size);
				size = n + w.text_size;
				begin = 0;
				break;
			}
			default:
				give();
				return kIoError;
			}
		}
		if (!again) {
			return kLinkLimit; // mounts in a circle
		}
	}
	return kLinkLimit;
}

bool Namespace::mount_path(uint32_t volume, uint32_t n, std::string_view& path) const
{
	for (uint32_t i = 0; i < mount_count_; i++) {
		if (mounts_[i].volume == volume && n-- == 0) {
			path = {mounts_[i].path, mounts_[i].path_size};
			return true;
		}
	}
	return false;
}

struct Namespace::Climb {
	Fid node;
	uint64_t ino;
	std::span<char> to;
	size_t size;
	char tail[KAOS_FS_PATH_MAX + 1]; // the path's end, which grows to the left
};

status_t Namespace::climb(const Caller& me, Climb& c, Fid at, size_t begin, uint32_t hop)
{
	Session* const s = session(me, at.volume);
	if (s == nullptr || hop == kHopsMax) {
		return s == nullptr ? kBadValue : kEntryNotFound;
	}
	{ // beneath the volume's floor
		char below[KAOS_FS_PATH_MAX + 1];
		size_t n = 0;
		bool cut = false;
		if (const status_t st = s->path(me, at.number, below, n, cut); st != 0 || cut) {
			return st != 0 ? st : kNameTooLong;
		}
		if (n != 0) {
			if (n + 1 > begin) {
				return kNameTooLong;
			}
			begin -= n;
			__builtin_memcpy(c.tail + begin, below, n);
			c.tail[--begin] = '/';
		}
	}
	const size_t rest = sizeof c.tail - begin;
	// A mount of this team through which the same node is found.
	for (uint32_t i = 0;; i++) {
		std::string_view mount;
		if (!mount_path(at.volume, i, mount)) {
			break;
		}
		size_t size = mount.size() + rest;
		if (size + (size == 0 ? 2 : 1) > c.to.size() || size > KAOS_FS_PATH_MAX) {
			return kNameTooLong;
		}
		if (!mount.empty()) {
			__builtin_memcpy(c.to.data(), mount.data(), mount.size());
		}
		if (rest != 0) {
			__builtin_memcpy(c.to.data() + mount.size(), c.tail + begin, rest);
		}
		if (size == 0) {
			c.to[size++] = '/';
		}
		c.to[size] = 0;
		Fid found;
		kaos_node_info there{};
		if (open(me, {c.to.data(), size}, KAOS_FS_WALK_NO_FOLLOW, 0, 0, found, &there) != 0) {
			continue;
		}
		(void)close(me, found);
		if (found.volume == c.node.volume && there.ino == c.ino) {
			c.size = size;
			return 0;
		}
	}
	// The directories that the volume covers, which stay the namespace's.
	status_t last = kEntryNotFound;
	for (uint32_t nth = 0;; nth++) {
		Fid up;
		{
			const Hold hold(lock_);
			if (above(me, at.volume, up, nth) != 0) {
				return last;
			}
		}
		last = climb(me, c, up, begin, hop + 1);
		if (last == 0) {
			return 0;
		}
	}
}

status_t Namespace::path_of(const Caller& me, Fid fid, std::span<char> to, size_t& size)
{
	Session* const s = session(me, fid.volume);
	kaos_node_info info{};
	if (s == nullptr || to.size() < 2) {
		return s == nullptr ? kBadValue : kNameTooLong;
	}
	if (const status_t st = s->stat(me, fid.number, info); st != 0) {
		return st;
	}
	Climb c{.node = fid, .ino = info.ino, .to = to, .size = 0, .tail = {}};
	const status_t r = climb(me, c, fid, sizeof c.tail, 0);
	size = c.size;
	return r;
}

status_t Namespace::volume_root(const Caller& me, uint32_t id, Fid& out)
{
	Fid root;
	std::string_view mount;
	{
		const Hold hold(lock_);
		for (uint32_t i = 0; i < crossed_count_; i++) {
			if (crossed_[i].mount != 0 && crossed_[i].to.volume == id) {
				root = crossed_[i].to;
			}
		}
	}
	if (root) {
		return open_at(me, root, {}, kOpenMost, KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY}, 0,
		               out);
	}
	if (!mount_path(id, 0, mount)) {
		return kEntryNotFound;
	}
	return open(me, mount.empty() ? std::string_view("/") : mount,
	            kOpenMost | KAOS_FS_WALK_DIRECTORY, KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY},
	            0, out);
}

status_t Namespace::close(const Caller& me, Fid fid)
{
	Session* s = session(me, fid.volume);
	if (s == nullptr) {
		return kBadValue;
	}
	const status_t r = s->close(me, fid.number);
	if (r != kBusy) { // its server has ended with the call: the next one may have the fid still
		give_number(fid.volume, fid.number);
	}
	return r;
}

status_t Namespace::device(const Caller& me, Fid fid, uint32_t access, uint32_t& device_class,
                           kaos_handle_t& driver)
{
	driver = 0;
	Session* s = session(me, fid.volume);
	if (s == nullptr) {
		return kBadValue;
	}
	uint32_t count = 0, got = 0;
	me.words[0] = fid.number;
	me.words[1] = access;
	const status_t r = s->raw(me, KAOS_VFS_DEVICE, 2, 0, count, got);
	if (r != 0) {
		return r;
	}
	if (got != 1 || count < 1) {
		for (uint32_t i = 0; i < got; i++) {
			kaos_handle_t h = me.words[count + i];
			service::close(h);
		}
		return kIoError;
	}
	device_class = uint32_t(me.words[0]);
	driver = me.words[count];
	return 0;
}

status_t Namespace::watch_mounts(const Caller& me, uint64_t cookie)
{
	if (const status_t s = mount_notes_.open(me, vfs_, KAOS_VFS_NOTICES); s != 0) {
		return s;
	}
	uint32_t count = 0, got = 0;
	me.words[0] = cookie;
	const status_t s = vfs_call(me, KAOS_VFS_WATCH_MOUNTS, 1, 0, count, got);
	if (s != 0) {
		mount_notes_.close();
	}
	return s;
}

} // namespace kaos::fs
