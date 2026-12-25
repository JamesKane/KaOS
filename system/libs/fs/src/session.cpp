// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/structs.h>
#include <kaos/fs/session.hpp>

namespace kaos::fs {

using service::Hold;
using service::kcall;

namespace {

constexpr size_t kPage = 4096;
constexpr uint64_t kSignalCookie = 1, kBellCookie = 2;
// status_t's values (Errors.h).
constexpr status_t kGeneral = INT32_MIN, kStorage = kGeneral + 0x6000, kPosix = kGeneral + 0x7000,
                   kDevice = kGeneral + 0xa000;
constexpr status_t kNoMemory = kGeneral + 0, kIoError = kGeneral + 1, kBadValue = kGeneral + 5,
                   kTimedOut = kGeneral + 9, kWouldBlock = kGeneral + 11, kBusy = kGeneral + 14,
                   kNotAllowed = kGeneral + 15, kFileExists = kStorage + 2,
                   kEntryNotFound = kStorage + 3, kNameTooLong = kStorage + 4,
                   kBufferOverflow = kPosix + 41, kNotSupported = kPosix + 43,
                   kDeviceGone = kDevice + 10;

uint32_t g_ends = 0;
void ended()
{
	__atomic_fetch_add(&g_ends, 1, __ATOMIC_RELAXED);
}

constexpr uint64_t two(uint32_t low, uint32_t high)
{
	return low | uint64_t{high} << 32;
}

// One more handle with the same rights: a call takes what it is given.
kaos_handle_t copy_of(kaos_handle_t h)
{
	kaos_cap_info i{};
	if (kcall(KAOS_SYS_CAP_INFO, h, reinterpret_cast<uint64_t>(&i)).status != KAOS_OK) {
		return 0;
	}
	return kcall(KAOS_SYS_CAP_COPY, h, i.rights).r1;
}

bool peer_gone(kaos_handle_t bell)
{
	kaos_cap_info i{};
	return kcall(KAOS_SYS_CAP_INFO, bell, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK &&
	       (i.aux0 & KAOS_WS_PEER_GONE) != 0;
}

} // namespace

uint32_t server_ends()
{
	return __atomic_load_n(&g_ends, __ATOMIC_RELAXED);
}

status_t status_of_reply(uint64_t tag, uint64_t word)
{
	switch (tag) {
	case KAOS_FS_DONE:
		return 0;
	case KAOS_FS_ERROR:
		return status_t(word) < 0 ? status_t(word) : kIoError; // a server cannot say "fine" so
	case KAOS_FS_NOT_ALLOWED:
		return kNotAllowed;
	case KAOS_FS_NOT_FOUND:
		return kEntryNotFound;
	case KAOS_FS_BUSY:
	case KAOS_FS_NOT_READY:
		return kBusy;
	case KAOS_FS_NO_MEMORY:
		return kNoMemory;
	case KAOS_FS_LIMIT:
		return kBufferOverflow;
	case KAOS_FS_EXISTS:
		return kFileExists;
	case KAOS_FS_UNSUPPORTED:
		return kNotSupported;
	case KAOS_FS_WOULD_BLOCK:
		return kWouldBlock;
	case KAOS_FS_IO_ERROR:
		return kIoError;
	case KAOS_FS_GONE:
		return kDeviceGone;
	default:
		return kBadValue;
	}
}

void Session::adopt(kaos_handle_t badge)
{
	close_all();
	badge_ = badge;
}

void Session::close_all()
{
	notes_.close();
	for (Pair& p : pairs_) {
		end_rings(p);
	}
	service::close(badge_);
}

void Session::end_rings(Pair& p)
{
	p.out.reset();
	p.in.reset();
	p.mine.drop();
	p.theirs.drop();
	service::close(p.set);
	service::close(p.bell);
	service::close(p.ringer);
	service::close(p.signal);
	p.depth = 0;
	p.area = 0;
	p.gone = false;
}

// The reply's words are in me.words; `count` of them, the last `got` are handles.
status_t Session::call(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps,
                       uint32_t& count, uint32_t& got)
{
	const uint64_t until = patience != 0 ? service::now(*me.support) + patience : 0;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, badge_, tag, kaos_meta(words, caps), until, 0);
	count = got = 0;
	if (r.status == KAOS_TIMED_OUT) {
		return kTimedOut;
	}
	if (r.status == KAOS_CANCELED || (r.status == KAOS_OK && r.r1 == KAOS_FS_NOT_READY)) {
		ended();
	}
	if (r.status != KAOS_OK) {
		// REVOKED: the volume was given up. CANCELED: the server ended with the call (§4.12).
		return r.status == KAOS_REVOKED    ? kDeviceGone
		       : r.status == KAOS_CANCELED ? kBusy
		                                   : kIoError;
	}
	got = kaos_meta_recv_caps(r.r2);
	count = kaos_meta_words(r.r2);
	const status_t s = status_of_reply(r.r1, count != 0 ? me.words[0] : 0);
	if (s != 0) {
		for (uint32_t i = 0; i < got; i++) {
			kaos_handle_t h = me.words[count - got + i];
			service::close(h);
		}
		got = 0;
	}
	count -= got;
	return s;
}

status_t Session::call_text(const Caller& me, uint64_t tag, std::string_view a, std::string_view b,
                            uint32_t caps, uint32_t& count, uint32_t& got, size_t most)
{
	const size_t size = a.size() + b.size();
	if (size > most) {
		return kNameTooLong;
	}
	// Handles that go along are behind the text: they were put in words 5 and 6 by the caller.
	const kaos_handle_t first = caps != 0 ? me.words[5] : 0;
	uint32_t words = 5;
	if (size <= KAOS_FS_INLINE - 8 * size_t{caps}) {
		me.words[4] = size;
		const uint32_t more = uint32_t((size + 7) / 8);
		if (more != 0) {
			me.words[5 + more - 1] = 0;
		}
		char* to = reinterpret_cast<char*>(&me.words[5]);
		__builtin_memcpy(to, a.data(), a.size());
		__builtin_memcpy(to + a.size(), b.data(), b.size());
		words += more;
	} else {
		if (const status_t s = open_rings(me, pairs_[0]); s != 0) {
			return s;
		}
		char* to = reinterpret_cast<char*>(pairs_[0].client_area());
		__builtin_memcpy(to, a.data(), a.size());
		__builtin_memcpy(to + a.size(), b.data(), b.size());
		me.words[4] = KAOS_FS_PLACE_IN_AREA | size;
	}
	if (caps != 0) {
		me.words[words++] = first;
	}
	return call(me, tag, words, caps, count, got);
}

status_t Session::probe(const Caller& me, uint32_t& volume)
{
	uint32_t count = 0, got = 0;
	const status_t s = call(me, KAOS_FS_PROBE, 0, 0, count, got);
	volume = s == 0 && count >= 2 ? uint32_t(me.words[1]) : 0;
	return s;
}

status_t Session::walk(const Caller& me, uint32_t from, std::string_view path, uint32_t to,
                       uint32_t rights, uint32_t flags, uint32_t mode, uint32_t links, Walked& out)
{
	const Hold hold(pairs_[0].lock);
	out.text_size = 0;
	out.text[0] = 0;
	for (unsigned round = 0;; round++) {
		me.words[0] = two(from, to);
		me.words[1] = two(flags, rights);
		me.words[2] = two(mode, links);
		// Text that does not fit in the reply goes to the upper half of the server's area.
		const uint64_t half = pairs_[0].in ? uint64_t{KAOS_FS_AREA} / 2 : 0;
		me.words[3] = pairs_[0].in ? KAOS_FS_PLACE_IN_AREA | half << 32 | half : 0;
		uint32_t count = 0, got = 0;
		status_t s = call_text(me, KAOS_FS_WALK, path, {}, 0, count, got);
		if (s == kBufferOverflow && round == 0 && !pairs_[0].in) {
			// The fid may have been made: the number is this call's own, so it is closed and the
			// walk asked again with a place for the text.
			me.words[0] = 1;
			me.words[1] = to;
			(void)call(me, KAOS_FS_CLOSE, 2, 0, count, got);
			s = open_rings(me, pairs_[0]);
			if (s == 0) {
				continue;
			}
		}
		if (s != 0) {
			return s;
		}
		if (count < 2) {
			return kIoError;
		}
		out.result = uint32_t(me.words[0]);
		const uint32_t size = uint32_t(me.words[0] >> 32);
		const bool in_area = (me.words[1] >> 63) != 0;
		const uint64_t word1 = me.words[1] & ~(uint64_t{1} << 63);
		out.created = out.parent = false;
		out.mount = 0;
		out.links = 0;
		size_t at = 16;
		if (out.result == KAOS_FS_WALKED_DONE) {
			if (count < 2 + sizeof out.info / 8) {
				return kIoError;
			}
			__builtin_memcpy(&out.info, &me.words[2], sizeof out.info);
			at += sizeof out.info;
			out.created = (word1 & 1) != 0;
			out.parent = (word1 & 2) != 0;
		} else if (out.result == KAOS_FS_WALKED_MOUNT) {
			out.mount = word1;
		} else if (out.result == KAOS_FS_WALKED_LINK) {
			out.links = uint32_t(word1);
		} else if (out.result > KAOS_FS_WALKED_NO_ENTRY) {
			return kIoError;
		}
		if (size > KAOS_FS_PATH_MAX) {
			return kIoError;
		}
		if (in_area) {
			if (!pairs_[0].in || size > KAOS_FS_AREA / 2) {
				return kIoError;
			}
			__builtin_memcpy(out.text, pairs_[0].server_area() + KAOS_FS_AREA / 2, size);
		} else {
			if (at + size > size_t{count} * 8) {
				return kIoError;
			}
			__builtin_memcpy(out.text, reinterpret_cast<const char*>(me.words) + at, size);
		}
		out.text[size] = 0;
		out.text_size = size;
		return 0;
	}
}

status_t Session::dup(const Caller& me, uint32_t fid, uint32_t to, uint32_t rights)
{
	uint32_t count = 0, got = 0;
	me.words[0] = two(fid, to);
	me.words[1] = rights;
	return call(me, KAOS_FS_DUP, 2, 0, count, got);
}

status_t Session::close(const Caller& me, uint32_t fid)
{
	uint32_t count = 0, got = 0;
	me.words[0] = 1;
	me.words[1] = fid;
	return call(me, KAOS_FS_CLOSE, 2, 0, count, got);
}

status_t Session::stat(const Caller& me, uint32_t fid, kaos_node_info& out)
{
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	const status_t s = call(me, KAOS_FS_STAT, 1, 0, count, got);
	if (s == 0 && count < sizeof out / 8) {
		return kIoError;
	}
	if (s == 0) {
		__builtin_memcpy(&out, me.words, sizeof out);
	}
	return s;
}

status_t Session::set_stat(const Caller& me, uint32_t fid, uint32_t mask,
                           const kaos_node_info& with)
{
	uint32_t count = 0, got = 0;
	me.words[0] = two(fid, mask);
	me.words[1] = with.mode;
	me.words[2] = two(with.uid, with.gid);
	me.words[3] = with.size;
	me.words[4] = uint64_t(with.created);
	me.words[5] = uint64_t(with.modified);
	me.words[6] = uint64_t(with.accessed);
	return call(me, KAOS_FS_SET_STAT, 7, 0, count, got);
}

status_t Session::preallocate(const Caller& me, uint32_t fid, uint64_t offset, uint64_t length)
{
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	me.words[1] = offset;
	me.words[2] = length;
	return call(me, KAOS_FS_PREALLOCATE, 3, 0, count, got);
}

status_t Session::symlink(const Caller& me, uint32_t dir, std::string_view name,
                          std::string_view target)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = dir;
	me.words[1] = name.size();
	me.words[2] = me.words[3] = 0;
	return call_text(me, KAOS_FS_SYMLINK, name, target, 0, count, got);
}

status_t Session::link(const Caller& me, uint32_t fid, uint32_t dir, std::string_view name)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = two(fid, dir);
	me.words[1] = me.words[2] = me.words[3] = 0;
	return call_text(me, KAOS_FS_LINK, name, {}, 0, count, got);
}

status_t Session::rename(const Caller& me, uint32_t from, std::string_view old_name, uint32_t to,
                         std::string_view new_name, uint32_t flags)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = two(from, to);
	me.words[1] = two(uint32_t(old_name.size()), flags);
	me.words[2] = me.words[3] = 0;
	return call_text(me, KAOS_FS_RENAME_CALL, old_name, new_name, 0, count, got);
}

status_t Session::remove(const Caller& me, uint32_t dir, std::string_view name, uint32_t flags,
                         uint64_t ino)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = two(dir, flags);
	me.words[1] = ino;
	me.words[2] = me.words[3] = 0;
	return call_text(me, KAOS_FS_REMOVE, name, {}, 0, count, got);
}

status_t Session::read_link(const Caller& me, uint32_t fid, std::span<char> to, size_t& size)
{
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	const status_t s = call(me, KAOS_FS_READ_LINK, 1, 0, count, got);
	if (s != 0) {
		return s;
	}
	size = count != 0 ? me.words[0] : 0;
	if (size > to.size() || 8 + size > size_t{count} * 8) {
		return size > to.size() ? kBufferOverflow : kIoError;
	}
	__builtin_memcpy(to.data(), &me.words[1], size);
	return 0;
}

status_t Session::export_node(const Caller& me, uint32_t fid, uint32_t rights, kaos_handle_t& badge)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = two(fid, rights);
	me.words[1] = me.words[2] = me.words[3] = 0;
	const status_t s = call_text(me, KAOS_FS_EXPORT_CALL, {}, {}, 0, count, got);
	badge = s == 0 && got == 1 ? me.words[count] : 0;
	return s == 0 && badge == 0 ? kNoMemory : s;
}

status_t Session::map(const Caller& me, uint32_t fid, uint32_t rights, uint64_t offset,
                      uint64_t& first, uint64_t& bytes, kaos_handle_t& memory)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = two(fid, rights);
	me.words[1] = offset;
	me.words[2] = me.words[3] = 0;
	const status_t s = call_text(me, KAOS_FS_MAP, {}, {}, 0, count, got);
	memory = s == 0 && got == 1 && count >= 2 ? me.words[count] : 0;
	first = s == 0 ? me.words[0] : 0;
	bytes = s == 0 ? me.words[1] : 0;
	return s == 0 && memory == 0 ? kNoMemory : s;
}

status_t Session::export_entry(const Caller& me, uint32_t dir, std::string_view name,
                               uint32_t rights, kaos_handle_t& badge)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = two(dir, rights);
	me.words[1] = KAOS_FS_EXPORT_ENTRY;
	me.words[2] = me.words[3] = 0;
	const status_t s = call_text(me, KAOS_FS_EXPORT_CALL, name, {}, 0, count, got);
	badge = s == 0 && got == 1 ? me.words[count] : 0;
	return s == 0 && badge == 0 ? kNoMemory : s;
}

status_t Session::redeem(const Caller& me, kaos_handle_t badge, uint32_t to, uint32_t rights,
                         bool make, kaos_node_info* info)
{
	// The badge is sent as a copy: the caller keeps its own.
	const kaos_handle_t copy = copy_of(badge);
	if (copy == 0) {
		return kBadValue;
	}
	uint32_t count = 0, got = 0;
	me.words[0] = two(to, rights);
	me.words[1] = make ? two(1, 0644) : 0;
	me.words[2] = copy;
	const status_t s = call(me, KAOS_FS_REDEEM, 3, 1, count, got);
	kaos_handle_t mine = copy; // the server has its own
	service::close(mine);
	if (s != 0) {
		return s;
	}
	if (count < 1 + sizeof *info / 8) {
		return kIoError;
	}
	if (info != nullptr) {
		__builtin_memcpy(info, &me.words[1], sizeof *info);
	}
	return 0;
}

status_t Session::describe(const Caller& me, kaos_handle_t badge, Described& out)
{
	const kaos_handle_t copy = copy_of(badge);
	if (copy == 0) {
		return kBadValue;
	}
	uint32_t count = 0, got = 0;
	me.words[0] = copy;
	const status_t s = call(me, KAOS_FS_DESCRIBE, 1, 1, count, got);
	kaos_handle_t mine = copy;
	service::close(mine);
	if (s != 0) {
		return s;
	}
	if (count < 3) {
		return kIoError;
	}
	out.entry = uint32_t(me.words[0]) == 1;
	out.rights = uint32_t(me.words[0] >> 32);
	out.ino = me.words[1];
	out.directory = me.words[2];
	const size_t size = (size_t{count} - 3) * 8;
	const char* name = reinterpret_cast<const char*>(&me.words[3]);
	out.name_size = 0;
	while (out.name_size < size && out.name_size < KAOS_FS_NAME_MAX && name[out.name_size] != 0) {
		out.name[out.name_size] = name[out.name_size];
		out.name_size++;
	}
	out.name[out.name_size] = 0;
	return 0;
}

status_t Session::path(const Caller& me, uint32_t fid, std::span<char> to, size_t& size, bool& cut)
{
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	const status_t s = call(me, KAOS_FS_PATH, 1, 0, count, got);
	if (s != 0) {
		return s;
	}
	if (count < 2 || 16 + me.words[0] > size_t{count} * 8) {
		return kIoError;
	}
	size = me.words[0];
	cut = me.words[1] != 0;
	if (size > to.size()) {
		return kBufferOverflow;
	}
	__builtin_memcpy(to.data(), &me.words[2], size);
	return 0;
}

status_t Session::lock(const Caller& me, uint32_t fid, uint32_t op, bool wait)
{
	uint32_t count = 0, got = 0;
	me.words[0] = two(fid, op);
	me.words[1] = wait ? 0 : uint64_t{KAOS_FS_LOCK_NO_WAIT};
	return call(me, KAOS_FS_LOCK, 2, 0, count, got);
}

status_t Session::info(const Caller& me, kaos_fs_info& out)
{
	uint32_t count = 0, got = 0;
	const status_t s = call(me, KAOS_FS_INFO, 0, 0, count, got);
	if (s == 0 && count < sizeof out / 8) {
		return kIoError;
	}
	if (s == 0) {
		__builtin_memcpy(&out, me.words, sizeof out);
		out.fs_name[sizeof out.fs_name - 1] = 0;
		out.volume_name[sizeof out.volume_name - 1] = 0;
	}
	return s;
}

status_t Session::by_id(const Caller& me, uint64_t ino, uint32_t to, uint32_t rights)
{
	uint32_t count = 0, got = 0;
	me.words[0] = two(to, rights);
	me.words[1] = ino;
	return call(me, KAOS_FS_BY_ID, 2, 0, count, got);
}

status_t Session::attr_info(const Caller& me, uint32_t fid, std::string_view name, uint32_t& type,
                            uint64_t& size)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	me.words[1] = me.words[2] = me.words[3] = 0;
	const status_t s = call_text(me, KAOS_FS_ATTR_INFO, name, {}, 0, count, got);
	if (s == 0 && count < 2) {
		return kIoError;
	}
	if (s == 0) {
		type = uint32_t(me.words[0]);
		size = me.words[1];
	}
	return s;
}

status_t Session::attr_remove(const Caller& me, uint32_t fid, std::string_view name)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	me.words[1] = me.words[2] = me.words[3] = 0;
	return call_text(me, KAOS_FS_ATTR_REMOVE, name, {}, 0, count, got);
}

status_t Session::attr_rename(const Caller& me, uint32_t fid, std::string_view from,
                              std::string_view to)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	me.words[1] = from.size();
	me.words[2] = me.words[3] = 0;
	return call_text(me, KAOS_FS_ATTR_RENAME, from, to, 0, count, got);
}

status_t Session::attr_list(const Caller& me, uint32_t fid, uint64_t cookie, uint64_t& next,
                            std::span<char> name, size_t& name_size, uint32_t& type, uint64_t& size)
{
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	me.words[1] = cookie;
	const status_t s = call(me, KAOS_FS_ATTR_LIST, 2, 0, count, got);
	if (s != 0) {
		return s;
	}
	if (count < 3) {
		return kIoError;
	}
	next = me.words[0];
	type = uint32_t(me.words[1]);
	size = me.words[2];
	const char* text = reinterpret_cast<const char*>(&me.words[3]);
	const size_t room = (size_t{count} - 3) * 8;
	name_size = 0;
	while (name_size < room && text[name_size] != 0) {
		if (name_size == name.size()) {
			return kBufferOverflow;
		}
		name[name_size] = text[name_size];
		name_size++;
	}
	return 0;
}

// ---- Indexes and queries (LLD-06.5 §3) ----

status_t Session::index_create(const Caller& me, uint32_t fid, std::string_view name, uint32_t type)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	me.words[1] = type;
	me.words[2] = me.words[3] = 0;
	return call_text(me, KAOS_FS_INDEX_CREATE, name, {}, 0, count, got);
}

status_t Session::index_remove(const Caller& me, uint32_t fid, std::string_view name)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	me.words[0] = fid;
	me.words[1] = me.words[2] = me.words[3] = 0;
	return call_text(me, KAOS_FS_INDEX_REMOVE, name, {}, 0, count, got);
}

status_t Session::index_list(const Caller& me, uint64_t cookie, uint64_t& next, IndexInfo& out)
{
	uint32_t count = 0, got = 0;
	me.words[0] = cookie;
	const status_t s = call(me, KAOS_FS_INDEX_LIST, 1, 0, count, got);
	if (s != 0) {
		return s;
	}
	if (count < 4) {
		return kIoError;
	}
	next = me.words[0];
	out.type = uint32_t(me.words[1]);
	out.state = uint32_t(me.words[1] >> 32);
	out.entries = me.words[2];
	out.built = uint32_t(me.words[3]);
	const char* text = reinterpret_cast<const char*>(&me.words[4]);
	const size_t room = (size_t{count} - 4) * 8;
	out.name_size = 0;
	while (out.name_size < room && out.name_size < KAOS_FS_NAME_MAX && text[out.name_size] != 0) {
		out.name[out.name_size] = text[out.name_size];
		out.name_size++;
	}
	out.name[out.name_size] = 0;
	return 0;
}

status_t Session::tend(const Caller& me, uint32_t op, uint32_t fid, uint64_t from,
                       std::span<kaos_fs_bad> bad, size_t& records, kaos_fs_tend& out)
{
	uint32_t count = 0, got = 0;
	records = 0;
	me.words[0] = op;
	me.words[1] = fid;
	me.words[2] = from;
	if (const status_t s = call(me, KAOS_FS_TEND, 3, 0, count, got); s != 0) {
		return s;
	}
	constexpr uint32_t kHead = sizeof(kaos_fs_tend) / 8, kEach = sizeof(kaos_fs_bad) / 8;
	if (count < kHead) {
		return kIoError;
	}
	__builtin_memcpy(&out, &me.words[0], sizeof out);
	const size_t there = (count - kHead) / kEach;
	records = there < bad.size() ? there : bad.size();
	__builtin_memcpy(bad.data(), &me.words[kHead], records * sizeof(kaos_fs_bad));
	return 0;
}

status_t Session::query(const Caller& me, uint32_t fid, std::string_view text, uint32_t flags,
                        uint64_t cookie, Query& out)
{
	const Hold hold(pairs_[0].lock);
	uint32_t count = 0, got = 0;
	out = {};
	me.words[0] = fid;
	me.words[1] = flags;
	me.words[2] = cookie;
	me.words[3] = 0;
	const status_t s = call_text(me, KAOS_FS_QUERY_CALL, text, {}, 0, count, got, 4096);
	if (s == kNameTooLong) {
		out.fault = 8; // the text is too long (§4.2)
		return kBadValue;
	}
	if (s == kBadValue && count >= 3) {
		out.place = uint32_t(me.words[1]);
		out.fault = uint32_t(me.words[2]);
	}
	if (s != 0) {
		return s;
	}
	if (count < 2) {
		return kIoError;
	}
	out.number = me.words[0];
	out.scan = (me.words[1] & 1) != 0;
	return 0;
}

status_t Session::query_next(const Caller& me, uint64_t number, std::span<std::byte> to,
                             size_t& done, bool& end)
{
	const Hold hold(pairs_[0].lock);
	done = 0;
	end = false;
	if (const status_t s = open_rings(me, pairs_[0]); s != 0) {
		return s;
	}
	// What does not fit in the reply comes by the upper half of the server's area.
	const uint64_t half = uint64_t{KAOS_FS_AREA} / 2, room = to.size() < half ? to.size() : half;
	uint32_t count = 0, got = 0;
	me.words[0] = number;
	me.words[1] = KAOS_FS_PLACE_IN_AREA | half << 32 | room;
	const status_t s = call(me, KAOS_FS_QUERY_NEXT, 2, 0, count, got);
	if (s != 0) {
		return s;
	}
	if (count < 2) {
		return kIoError;
	}
	const uint64_t size = me.words[0];
	const bool in_area = (me.words[1] >> 63) != 0;
	end = (me.words[1] & 1) != 0;
	if (size > room || (!in_area && size > (size_t{count} - 2) * 8)) {
		return kIoError;
	}
	__builtin_memcpy(to.data(),
	                 in_area ? pairs_[0].server_area() + half
	                         : reinterpret_cast<const std::byte*>(&me.words[2]),
	                 size);
	done = size;
	return 0;
}

status_t Session::query_close(const Caller& me, uint64_t number)
{
	uint32_t count = 0, got = 0;
	me.words[0] = number;
	me.words[1] = 0;
	return call(me, KAOS_FS_QUERY_NEXT, 2, 0, count, got);
}

status_t Session::redeem_token(const Caller& me, uint64_t number, uint64_t ino, uint64_t token,
                               uint32_t to, uint32_t rights, kaos_node_info* info)
{
	uint32_t count = 0, got = 0;
	me.words[0] = two(to, rights);
	me.words[1] = token;
	me.words[2] = number;
	me.words[3] = ino;
	const status_t s = call(me, KAOS_FS_REDEEM, 4, 0, count, got);
	if (s != 0) {
		return s;
	}
	if (count < 1 + sizeof *info / 8) {
		return kIoError;
	}
	if (info != nullptr) {
		__builtin_memcpy(info, &me.words[1], sizeof *info);
	}
	return 0;
}

// ---- Notices (LLD-06.6 §3.1, §4.2) ----

void NoticePort::close()
{
	reader_.detach();
	mine_.drop();
	theirs_.drop();
	service::close(set_);
	service::close(bell_);
	service::close(signal_);
}

status_t NoticePort::open(const Caller& me, kaos_handle_t to, uint64_t tag, uint64_t until)
{
	close();
	constexpr uint64_t kSlots = KAOS_FS_NOTICE_SLOTS;
	const size_t theirs_bytes = (notice_server_bytes(kSlots) + kPage - 1) & ~(kPage - 1);
	signal_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	set_ = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	const kaos_sysret bell = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal_, 1);
	bell_ = bell.r1;
	kaos_handle_t ringer = bell.r2;
	const bool good =
	    bell.status == KAOS_OK && set_ != 0 &&
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, signal_, 1, kSignalCookie).status == KAOS_OK &&
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, bell_, KAOS_WS_PEER_GONE, kBellCookie).status ==
	        KAOS_OK &&
	    mine_.make(kPage) && NoticeReader::format(mine_.at, kPage) && mine_.seal();
	kaos_handle_t view = good ? service::copy_for(mine_.memory, false) : 0;
	if (view == 0) {
		service::close(ringer);
		close();
		return kNoMemory;
	}
	me.words[0] = KAOS_FS_NOTICE_VERSION;
	me.words[1] = kSlots;
	me.words[2] = view;
	me.words[3] = ringer;
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, to, tag, kaos_meta(4, 2), until, 0);
	service::close(view);
	service::close(ringer); // else the server's end would not show
	if (r.status != KAOS_OK) {
		close();
		return r.status == KAOS_TIMED_OUT  ? kTimedOut
		       : r.status == KAOS_REVOKED  ? kDeviceGone
		       : r.status == KAOS_CANCELED ? kBusy
		                                   : kIoError;
	}
	const uint32_t got = kaos_meta_recv_caps(r.r2), count = kaos_meta_words(r.r2);
	kaos_handle_t theirs = got == 1 && count == 2 ? me.words[1] : 0;
	const status_t s = status_of_reply(r.r1, count != 0 ? me.words[0] : 0);
	const bool right = s == 0 && theirs != 0 && me.words[0] == kSlots &&
	                   theirs_.take(theirs, theirs_bytes, KAOS_PROT_READ) &&
	                   reader_.attach(mine_.at, kPage, theirs_.at, theirs_bytes);
	for (uint32_t i = 0; i < got; i++) {
		kaos_handle_t h = me.words[count - got + i];
		service::close(h);
	}
	if (!right) {
		close();
		return s != 0 ? s : kIoError; // it does not hold to the protocol
	}
	return 0;
}

status_t NoticePort::wait(uint64_t until)
{
	for (;;) {
		if (!reader_.attached()) {
			return kIoError;
		}
		if (!reader_.prepare_wait()) {
			reader_.end_wait();
			return 0;
		}
		if (kcall(KAOS_SYS_SIGNAL_WAIT, signal_, 1, 1 /* no wait */).status == KAOS_OK) {
			reader_.end_wait();
			continue;
		}
		(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, signal_, 1, kSignalCookie);
		kaos_wait_event e[2]{};
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e), 2, until);
		reader_.end_wait();
		if (r.status != KAOS_OK) {
			return r.status == KAOS_TIMED_OUT ? kTimedOut : kIoError;
		}
		for (uint64_t i = 0; i < r.r1; i++) {
			if (e[i].cookie == kBellCookie) {
				return kBusy; // the server's ringer has gone: the server has ended
			}
		}
	}
}

status_t Session::open_notices(const Caller& me)
{
	return notes_.open(me, badge_, KAOS_FS_NOTICES,
	                   patience != 0 ? service::now(*me.support) + patience : 0);
}

status_t Session::watch(const Caller& me, uint32_t fid, uint32_t flags, uint64_t cookie)
{
	uint32_t count = 0, got = 0;
	me.words[0] = two(fid, flags);
	me.words[1] = cookie;
	return call(me, KAOS_FS_WATCH_CALL, 2, 0, count, got);
}

status_t Session::unwatch(const Caller& me, uint64_t cookie, uint64_t ino, uint64_t& ended)
{
	uint32_t count = 0, got = 0;
	me.words[0] = cookie;
	me.words[1] = ino;
	const status_t s = call(me, KAOS_FS_UNWATCH, 2, 0, count, got);
	ended = s == 0 && count >= 1 ? me.words[0] : 0;
	return s;
}

// ---- The ring ----

status_t Session::open_rings(const Caller& me, Pair& p, uint64_t area)
{
	const uint32_t ends = server_ends();
	if (p.in && p.area >= area && (p.ends == ends || !peer_gone(p.bell))) {
		p.ends = ends;
		return 0;
	}
	// Too small, or its server has ended while no request was on its way: nobody needs to know.
	end_rings(p);
	constexpr uint32_t depth = KAOS_FS_RING_DEPTH;
	const uint64_t requests = kaos_fs_ring_bytes(sizeof(kaos_fs_request), depth),
	               completions = kaos_fs_ring_bytes(sizeof(kaos_fs_completion), depth);
	p.signal = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	p.set = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	const kaos_sysret bell = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, p.signal, 1);
	p.bell = bell.r1;
	kaos_handle_t ringer = bell.r2;
	const bool good =
	    bell.status == KAOS_OK && p.set != 0 &&
	    kcall(KAOS_SYS_WAITSET_WATCH, p.set, p.signal, 1, kSignalCookie).status == KAOS_OK &&
	    kcall(KAOS_SYS_WAITSET_WATCH, p.set, p.bell, KAOS_WS_PEER_GONE, kBellCookie).status ==
	        KAOS_OK &&
	    p.mine.make(requests + kPage + area) &&
	    Out::format(p.mine.at, requests, sizeof(kaos_fs_request), depth, KAOS_FS_RING_REQUESTS) &&
	    In::format(p.mine.at + requests, kPage) && p.mine.seal();
	const kaos_handle_t view = good ? service::copy_for(p.mine.memory, false) : 0;
	if (view == 0) {
		service::close(ringer);
		end_rings(p);
		return kNoMemory;
	}
	// The words of the caller's own call are saved: this one comes in between.
	uint64_t kept[7];
	__builtin_memcpy(kept, me.words, sizeof kept);
	me.words[0] = KAOS_FS_VERSION;
	me.words[1] = uint64_t(&p - pairs_);
	me.words[2] = depth;
	me.words[3] = area;
	me.words[4] = area;
	me.words[5] = view;
	me.words[6] = ringer;
	uint32_t count = 0, got = 0;
	const status_t s = call(me, KAOS_FS_RINGS, 7, 2, count, got);
	kaos_handle_t sent = view;
	service::close(sent);
	service::close(ringer); // else the server's end would not show
	if (s != 0) {
		end_rings(p);
		return s;
	}
	kaos_handle_t theirs = got == 2 ? me.words[count] : 0;
	p.ringer = got == 2 ? me.words[count + 1] : 0;
	bool right = got == 2 && count == 3 && me.words[0] == depth && me.words[1] == area &&
	             me.words[2] == area &&
	             p.theirs.take(theirs, completions + kPage + area, KAOS_PROT_READ);
	if (right) {
		p.out = Out::attach(p.mine.at, requests, p.theirs.at + completions, kPage,
		                    sizeof(kaos_fs_request), KAOS_FS_RING_REQUESTS);
		p.in = In::attach(p.mine.at + requests, kPage, p.theirs.at, completions,
		                  sizeof(kaos_fs_completion), KAOS_FS_RING_COMPLETIONS);
		right = p.out && p.in && p.in->slot_count() == depth;
	}
	service::close(theirs);
	if (!right) {
		end_rings(p);
		return kIoError; // it does not hold to the protocol
	}
	__builtin_memcpy(me.words, kept, sizeof kept);
	p.depth = depth;
	p.area = area;
	p.ends = ends;
	return 0;
}

// One request and its completion. The lock is held.
status_t Session::ring(const Caller& me, Pair& p, kaos_fs_request& q, kaos_fs_completion& out)
{
	if (!p.in) {
		return kIoError;
	}
	const uint64_t until = patience != 0 ? service::now(*me.support) + patience : 0;
	q.tag = ++p.tags;
	Out& to = ring::there(p.out);
	In& from = ring::there(p.in);
	if (to.space() == 0) {
		return kIoError; // one at a time: it cannot be full
	}
	to.put(0, &q);
	if (to.publish(1)) {
		(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, p.ringer);
	}
	for (;;) {
		if (from.broken() || to.broken()) {
			end_rings(p);
			return kIoError;
		}
		if (from.prepare_wait(1) == ring::Wait::go || from.ready() != 0) {
			from.end_wait();
			from.get(0, &out);
			if (from.release(1)) {
				(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, p.ringer);
			}
			if (out.tag != q.tag) {
				end_rings(p); // it answers what was not asked
				return kIoError;
			}
			return out.status <= 0 ? out.status : kIoError;
		}
		if (p.gone) {
			// The server has ended (§4.12): the rings are opened again by the next request, and
			// this one is the caller's to repeat.
			ended();
			end_rings(p);
			return kBusy;
		}
		if (kcall(KAOS_SYS_SIGNAL_WAIT, p.signal, 1, 1 /* no wait */).status == KAOS_OK) {
			continue;
		}
		(void)kcall(KAOS_SYS_WAITSET_WATCH, p.set, p.signal, 1, kSignalCookie);
		kaos_wait_event e[2]{};
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, p.set, reinterpret_cast<uint64_t>(e), 2, until);
		if (r.status != KAOS_OK) {
			end_rings(p);
			return r.status == KAOS_TIMED_OUT ? kTimedOut : kIoError;
		}
		for (uint64_t i = 0; i < r.r1; i++) {
			p.gone = p.gone || e[i].cookie == kBellCookie;
		}
	}
}

// ---- A pair for each request ----

class Session::Taken
{
  public:
	Taken(Session& s, bool sync) : p_(take(s, sync)) {}
	~Taken() { p_.lock.release(); }
	Taken(const Taken&) = delete;
	Taken& operator=(const Taken&) = delete;
	Pair& operator*() const { return p_; }

	// The first pair that carries requests gets a large area once the program has moved much.
	status_t open(Session& s, const Caller& me) const
	{
		const bool large =
		    &p_ == &s.pairs_[1] && __atomic_load_n(&s.moved_, __ATOMIC_RELAXED) >= kGrowAfter;
		const status_t e = s.open_rings(me, p_, large ? kLargeArea : uint64_t{KAOS_FS_AREA});
		if (e == 0 || !large) {
			return e;
		}
		__atomic_store_n(&s.moved_, 0, __ATOMIC_RELAXED); // there is no memory for it: later, then
		return s.open_rings(me, p_);
	}

  private:
	static Pair& take(Session& s, bool sync)
	{
		constexpr uint32_t kLast = KAOS_FS_PAIRS - 1;
#ifdef KAOS_FS_FLAW_ONE_PAIR
		s.pairs_[1].lock.acquire();
		return s.pairs_[1];
#endif
		for (uint32_t i = sync ? kLast : 1; i <= kLast; i++) {
			if (s.pairs_[i].lock.try_acquire()) {
				return s.pairs_[i];
			}
		}
		// Nobody but another SYNC waits behind a SYNC.
		const uint32_t turn = __atomic_fetch_add(&s.turns_, 1, __ATOMIC_RELAXED);
		Pair& p = s.pairs_[sync ? kLast : 1 + turn % (kLast - 1)];
		p.lock.acquire();
		return p;
	}

	static constexpr uint64_t kGrowAfter = 1024 * 1024, kLargeArea = 1024 * 1024;
	Pair& p_;
};

void Session::count_moved(const Pair& p, uint64_t bytes)
{
	if (bytes == p.area && p.area == KAOS_FS_AREA) {
		(void)__atomic_fetch_add(&moved_, bytes, __ATOMIC_RELAXED);
	}
}

status_t Session::read(const Caller& me, uint32_t fid, uint64_t offset, std::span<std::byte> to,
                       size_t& done)
{
	const Taken taken(*this, false);
	Pair& p = *taken;
	done = 0;
	if (const status_t s = taken.open(*this, me); s != 0) {
		return s;
	}
	kaos_fs_request q{};
	q.op = KAOS_FS_OP_READ;
	q.fid = fid;
	q.offset = offset;
	q.length = uint32_t(to.size() < p.area ? to.size() : p.area);
	kaos_fs_completion c{};
	const status_t s = ring(me, p, q, c);
	if (s != 0) {
		return s;
	}
	if (c.count > q.length) {
		return kIoError;
	}
	__builtin_memcpy(to.data(), p.server_area(), c.count);
	done = c.count;
	count_moved(p, done);
	return 0;
}

status_t Session::write(const Caller& me, uint32_t fid, uint64_t offset,
                        std::span<const std::byte> from, size_t& done)
{
	const Taken taken(*this, false);
	Pair& p = *taken;
	done = 0;
	if (const status_t s = taken.open(*this, me); s != 0) {
		return s;
	}
	kaos_fs_request q{};
	q.op = KAOS_FS_OP_WRITE;
	q.fid = fid;
	q.offset = offset;
	q.length = uint32_t(from.size() < p.area ? from.size() : p.area);
	__builtin_memcpy(p.client_area(), from.data(), q.length);
	kaos_fs_completion c{};
	const status_t s = ring(me, p, q, c);
	if (s == 0) {
		done = c.count <= q.length ? c.count : 0;
		count_moved(p, done);
	}
	return s;
}

status_t Session::append(const Caller& me, uint32_t fid, std::span<const std::byte> from,
                         uint64_t& end)
{
	const Taken taken(*this, false);
	Pair& p = *taken;
	if (from.size() > KAOS_FS_AREA) {
		return kBadValue; // an append is one piece, or it is not one
	}
	if (const status_t s = taken.open(*this, me); s != 0) {
		return s;
	}
	kaos_fs_request q{};
	q.op = KAOS_FS_OP_APPEND;
	q.fid = fid;
	q.length = uint32_t(from.size());
	__builtin_memcpy(p.client_area(), from.data(), q.length);
	kaos_fs_completion c{};
	const status_t s = ring(me, p, q, c);
	end = s == 0 ? c.value : 0;
	return s;
}

status_t Session::sync(const Caller& me, uint32_t fid, bool data_only)
{
	const Taken taken(*this, true);
	Pair& p = *taken;
	if (const status_t s = taken.open(*this, me); s != 0) {
		return s;
	}
	kaos_fs_request q{};
	q.op = KAOS_FS_OP_SYNC;
	q.fid = fid;
	q.flags = data_only ? uint16_t{KAOS_FS_SYNC_DATA_ONLY} : uint16_t{0};
	kaos_fs_completion c{};
	return ring(me, p, q, c);
}

status_t Session::read_dir(const Caller& me, uint32_t fid, uint64_t cookie, std::span<std::byte> to,
                           size_t& done, uint64_t& next)
{
	const Taken taken(*this, false);
	Pair& p = *taken;
	done = 0;
	next = 0;
	if (const status_t s = taken.open(*this, me); s != 0) {
		return s;
	}
	kaos_fs_request q{};
	q.op = KAOS_FS_OP_READDIR;
	q.fid = fid;
	q.offset = cookie;
	q.length = uint32_t(to.size() < p.area ? to.size() : p.area);
	kaos_fs_completion c{};
	const status_t s = ring(me, p, q, c);
	if (s != 0) {
		return s;
	}
	// The records are checked here, so that nobody behind this has to: each whole, each with
	// its name inside it.
	if (c.count > q.length) {
		return kIoError;
	}
	__builtin_memcpy(to.data(), p.server_area(), c.count);
	for (size_t at = 0; at < c.count;) {
		kaos_fs_dirent e{};
		if (c.count - at < sizeof e) {
			return kIoError;
		}
		__builtin_memcpy(&e, to.data() + at, sizeof e);
		if (e.size < sizeof e || e.size % 8 != 0 || e.size > c.count - at ||
		    sizeof e + size_t{e.name_length} > e.size) {
			return kIoError;
		}
		at += e.size;
	}
	done = c.count;
	next = c.value;
	return 0;
}

status_t Session::attr_read(const Caller& me, uint32_t fid, std::string_view name, uint64_t offset,
                            std::span<std::byte> to, size_t& done, uint32_t& type, uint64_t& size)
{
	const Taken taken(*this, false);
	Pair& p = *taken;
	done = 0;
	if (name.size() > KAOS_FS_NAME_MAX) {
		return kNameTooLong;
	}
	if (const status_t s = taken.open(*this, me); s != 0) {
		return s;
	}
	kaos_fs_request q{};
	q.op = KAOS_FS_OP_READ_ATTR;
	q.fid = fid;
	q.offset = offset;
	q.length = uint32_t(to.size() < p.area ? to.size() : p.area);
	q.name = 0;
	q.name_length = uint32_t(name.size());
	__builtin_memcpy(p.client_area(), name.data(), name.size());
	kaos_fs_completion c{};
	const status_t s = ring(me, p, q, c);
	if (s != 0) {
		return s;
	}
	if (c.count > q.length) {
		return kIoError;
	}
	__builtin_memcpy(to.data(), p.server_area(), c.count);
	done = c.count;
	size = c.value;
	type = uint32_t(c.reserved);
	return 0;
}

status_t Session::attr_write(const Caller& me, uint32_t fid, std::string_view name, uint32_t type,
                             uint64_t offset, std::span<const std::byte> from, bool truncate)
{
	const Taken taken(*this, false);
	Pair& p = *taken;
	if (name.size() > KAOS_FS_NAME_MAX || from.size() > KAOS_FS_AREA - 256) {
		return name.size() > KAOS_FS_NAME_MAX ? kNameTooLong : kBadValue;
	}
	if (const status_t s = taken.open(*this, me); s != 0) {
		return s;
	}
	kaos_fs_request q{};
	q.op = KAOS_FS_OP_WRITE_ATTR;
	q.flags = truncate ? uint16_t{KAOS_FS_ATTR_TRUNCATE} : uint16_t{0};
	q.fid = fid;
	q.offset = offset;
	q.name = 0;
	q.name_length = uint32_t(name.size());
	q.area = 256;
	q.length = uint32_t(from.size());
	q.reserved[0] = type;
	__builtin_memcpy(p.client_area(), name.data(), name.size());
	__builtin_memcpy(p.client_area() + 256, from.data(), from.size());
	kaos_fs_completion c{};
	return ring(me, p, q, c);
}

} // namespace kaos::fs
