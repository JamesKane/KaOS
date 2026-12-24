// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "logfile.hpp"

#include <kaos/service/service.hpp>

namespace kaos::log {

using fs::Folder;
using fs::status_t;

namespace {

constexpr char kName[] = "syslog", kStamp[] = "KAOS:log";
constexpr uint32_t kRaw = 0x52415754; // B_RAW_TYPE
constexpr uint32_t kRights =
    uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE | KAOS_FS_READ_ATTR | KAOS_FS_WRITE_ATTR;

std::span<const std::byte> bytes_of(const char* at, size_t size)
{
	return {reinterpret_cast<const std::byte*>(at), size};
}

// syslog, syslog.1, …
struct Name {
	char text[sizeof kName + 2]{};
	std::string_view view;
	explicit Name(uint32_t n)
	{
		__builtin_memcpy(text, kName, sizeof kName - 1);
		text[sizeof kName - 1] = '.';
		text[sizeof kName] = char('0' + n);
		view = {text, n == 0 ? sizeof kName - 1 : sizeof kName + 1};
	}
};

} // namespace

LogFile::Way LogFile::step(const Caller& me, bool now)
{
	status_t s = folder_.is_open() ? 0 : open(me);
	bool more = true;
	while (s == 0 && more) {
		s = write_some(me, more);
		if (s == Folder::kDeviceFull) {
			if (!drop_oldest(me)) {
				return Way::Full; // the file stays open, and the lines in the ring
			}
			s = 0;
		}
	}
	if (s == 0 && sync_at_ != 0 && (now || urgent_ || service::now(*me.support) >= sync_at_)) {
		s = sync(me);
	}
	if (s == 0) {
		return Way::Fine;
	}
	folder_.close();
	file_ = {};
	sync_at_ = 0; // with the next open(): what was written is looked at again
	return s == Folder::kNotSupported ? Way::Never : Way::NoVolume;
}

status_t LogFile::open(const Caller& me)
{
	if (const status_t s = folder_.open(me); s != 0) {
		return s;
	}
	kaos_node_info info{};
	const status_t s =
	    folder_.open_file(me, kName, KAOS_FS_WALK_CREATE, kRights, 0644, file_, &info);
	return s != 0 ? s : resume(me, info.size);
}

// Where to go on in the file that is there now, of `size` bytes.
status_t LogFile::resume(const Caller& me, uint64_t size)
{
	if (mark_count_ == 0) {
		// The first look. After a restart the ring has the kernel's records from the first on, of
		// which the file may have some.
		Mark m{.end = size, .serial = 0, .kernel = 0};
		Stamp stamp{};
		size_t done = 0;
		uint32_t type = 0;
		uint64_t length = 0;
		const status_t s = folder_.session().attr_read(me, file_.number, kStamp, 0,
		                                               std::as_writable_bytes(std::span(&stamp, 1)),
		                                               done, type, length);
		if (s == 0 && done == sizeof stamp && stamp.boot[0] == boot_[0] &&
		    stamp.boot[1] == boot_[1]) {
			m.kernel = stamp.kernel;
		}
		// A machine that lost its power may have left half a line.
		std::byte last{'\n'};
		if (size != 0) {
			const status_t r = folder_.session().read(me, file_.number, size - 1, {&last, 1}, done);
			if (r != 0) {
				return r;
			}
		}
		if (last != std::byte{'\n'}) {
			const status_t w = folder_.write(me, file_, m.end++, bytes_of("\n", 1));
			if (w != 0) {
				return w;
			}
		}
		marks_[0] = m;
		mark_count_ = 1;
		return 0;
	}
#ifdef KAOS_LOG_FLAW_TRUST
	return 0;
#endif
	// What this wrote is there up to some offset; whole lines of it count. Less than the last sync
	// had: it is another file, for the rotation was done, or somebody took it away.
	if (size < marks_[0].end) {
		marks_[0].end = size;
		mark_count_ = 1;
	}
	while (marks_[mark_count_ - 1].end > size) {
		mark_count_--;
	}
	const uint64_t end = marks_[mark_count_ - 1].end;
	if (end == size) {
		return 0;
	}
	kaos_node_info with{};
	with.size = end;
	return folder_.session().set_stat(me, file_.number, KAOS_FS_SET_SIZE, with);
}

status_t LogFile::write_some(const Caller& me, bool& more)
{
	if (mark_count_ == kMarks) {
		if (const status_t s = sync(me); s != 0) {
			return s;
		}
	}
	const Mark from = marks_[mark_count_ - 1];
	const size_t room = sizeof piece_ - kNoteMax < most_ ? sizeof piece_ - kNoteMax : most_;
	Ring::Taken t;
	{
		const service::Hold hold(lock_);
		t = ring_.take(from.serial, from.kernel, {piece_ + kNoteMax, room});
	}
	more = t.serial != from.serial;
	if (!more) {
		return 0;
	}
	// The note goes before the lines, into the room that was kept for it.
	const char* begin = piece_ + kNoteMax;
	if (t.lost != 0) {
		service::TextOf<kNoteMax> note;
		const kaos_support_page& support = *me.support;
		write_line(note, clock_of(support), service::now(support), 4, "syslog_daemon", 0, "");
		note.cut(note.size() - 1);
		note << t.lost << " lines are lost: they came faster than the disk\n";
		begin -= note.size();
		__builtin_memcpy(piece_ + kNoteMax - note.size(), note.data(), note.size());
		t.size += note.size();
	}
	if (t.size != 0) {
		if (from.end != 0 && from.end + t.size > most_) {
			return rotate(me); // and then the same lines once more
		}
		if (const status_t s = folder_.write(me, file_, from.end, bytes_of(begin, t.size));
		    s != 0) {
			return s;
		}
		sync_at_ = sync_at_ != 0 ? sync_at_ : service::now(*me.support) + kSyncAfter;
	}
	urgent_ = urgent_ || t.worst <= KAOS_LOG_LEVEL_ERROR;
	marks_[mark_count_++] = {from.end + t.size, t.serial, t.kernel};
	return t.kernel != from.kernel ? stamp(me, t.kernel) : 0;
}

status_t LogFile::sync(const Caller& me)
{
	const status_t s = folder_.session().sync(me, file_.number, false);
	if (s == 0) {
		marks_[0] = marks_[mark_count_ - 1];
		mark_count_ = 1;
		sync_at_ = 0;
		urgent_ = false;
	}
	return s;
}

status_t LogFile::stamp(const Caller& me, uint64_t kernel)
{
#ifdef KAOS_LOG_FLAW_NO_STAMP
	return 0;
#endif
	const Stamp stamp{.boot = {boot_[0], boot_[1]}, .kernel = kernel};
	return folder_.session().attr_write(me, file_.number, kStamp, kRaw, 0,
	                                    std::as_bytes(std::span(&stamp, 1)), true);
}

// If this ends half way, open() finds the old file or a new one, and resume() knows which.
status_t LogFile::rotate(const Caller& me)
{
	status_t s = sync(me);
	if (s != 0) {
		return s;
	}
	(void)folder_.close_file(me, file_);
	file_ = {};
	for (uint32_t n = kOlderFiles; n != 0; n--) {
		s = folder_.rename(me, Name(n - 1).view, Name(n).view);
		if (s != 0 && s != Folder::kEntryNotFound) {
			return s;
		}
	}
	s = folder_.open_file(me, kName, KAOS_FS_WALK_CREATE, kRights, 0644, file_);
	if (s != 0) {
		return s;
	}
	marks_[0].end = 0;
	return marks_[0].kernel != 0 ? stamp(me, marks_[0].kernel) : 0;
}

bool LogFile::drop_oldest(const Caller& me)
{
	for (uint32_t n = kOlderFiles; n != 0; n--) {
		if (folder_.remove(me, Name(n).view) == 0) {
			// The blocks are free once a transaction has seen it.
			return folder_.session().sync(me, file_.number, false) == 0;
		}
	}
	return false;
}

} // namespace kaos::log
