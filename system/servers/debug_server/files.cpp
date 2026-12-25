// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The reports as files of the user's (LLD-03.7 §4.5). The directory is opened anew for each: a
// crash is rare, and the volume may have gone since the last one.
#include "server.hpp"

#include <kaos/fs/folder.hpp>
#include <kaos/service/time.hpp>
#include <stdlib.h>

namespace kaos::debug {

using fs::Folder;
using fs::status_t;

namespace {

constexpr char kFolder[] = "/home/config/settings/debug/crash_reports";
constexpr std::string_view kEnd = ".report", kNew = ".new";
constexpr uint64_t kPatience = 10'000'000'000;
constexpr uint32_t kKept = 50, kSeen = 256;
constexpr uint64_t kKeptBytes = uint64_t{32} * 1024 * 1024;

struct Old {
	int64_t when;
	uint64_t size;
	uint32_t name_size; // 0: it is gone
	char name[KAOS_FS_NAME_MAX + 1];
};
struct Room {
	Old old[kSeen];
	std::byte entries[4096];
};

// The program chose its name: only what every shell and every mail program takes stays of it.
void write_name(service::Text& out, const Report& r)
{
	for (const char c : r.names.name_view()) {
		const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		                   (c >= '0' && c <= '9') || c == '_' || c == '+' ||
		                   (c == '.' && out.size() != 0) || (c == '-' && out.size() != 0);
		out.put(plain ? c : '_');
	}
	if (r.names.name_size == 0) {
		out << "unknown";
	}
	if (r.utc != 0) {
		service::TextOf<32> t; // 2026-12-23T14:02:11Z
		service::write_utc(t, r.utc);
		out << "-";
		for (const char c : t.view()) {
			if (c != ':' && c != 'Z') {
				out.put(c == 'T' ? '-' : c);
			}
		}
	} else {
		out << "-boot" << r.uptime / 1'000'000'000;
	}
	out << "-" << r.koid << kstd::StrView(kEnd.data(), kEnd.size());
}

// The oldest go, down to kKept files and kKeptBytes, but not `newest`, whose time may be that of a
// clock which nobody has set. What cannot be looked at is left alone.
void prune(Folder& folder, const Caller& me, std::string_view newest)
{
	auto* const room = static_cast<Room*>(malloc(sizeof(Room)));
	if (room == nullptr) {
		return;
	}
	uint32_t seen = 0, count = 0;
	uint64_t bytes = 0;
	(void)folder.list(me, room->entries, [&](std::string_view name, uint64_t /*ino*/) {
		if (seen < kSeen && name.size() > kEnd.size() &&
		    name.substr(name.size() - kEnd.size()) == kEnd) {
			Old& o = room->old[seen++];
			o.name_size = static_cast<uint32_t>(name.size());
			__builtin_memcpy(o.name, name.data(), name.size());
		}
	});
	for (uint32_t i = 0; i < seen; i++) {
		Old& o = room->old[i];
		fs::Fid f;
		kaos_node_info info{};
		if (folder.open_file(me, {o.name, o.name_size}, 0, KAOS_FS_READ, 0, f, &info) != 0) {
			o.name_size = 0;
			continue;
		}
		(void)folder.close_file(me, f);
		o.when = info.modified;
		o.size = info.size;
		count++;
		bytes += info.size;
	}
	while (count > kKept || (bytes > kKeptBytes && count > 1)) {
		Old* oldest = nullptr;
		for (uint32_t i = 0; i < seen; i++) {
			Old& o = room->old[i];
			oldest = o.name_size != 0 && std::string_view(o.name, o.name_size) != newest &&
			                 (oldest == nullptr || o.when < oldest->when)
			             ? &o
			             : oldest;
		}
		if (oldest == nullptr) {
			break;
		}
		(void)folder.remove(me, {oldest->name, oldest->name_size});
		oldest->name_size = 0;
		count--;
		bytes -= oldest->size;
	}
	free(room);
}

status_t put(Folder& folder, const Caller& me, const Report& r, std::string_view name)
{
	fs::Fid f;
	status_t s = folder.open_file(me, kNew, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_TRUNCATE,
	                              uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE, 0600, f);
	if (s != 0) {
		return s;
	}
	// What the file is, and the format's version: the log's copy goes without.
	static constexpr std::string_view kHead = "KaOS crash report 1\n";
	s = folder.write(me, f, 0, std::as_bytes(std::span(kHead)));
	s = s == 0 ? folder.write(me, f, kHead.size(),
	                          {reinterpret_cast<const std::byte*>(r.text), r.size})
	           : s;
	s = s == 0 ? folder.session().sync(me, f.number, false) : s;
	s = s == 0 ? folder.rename(me, kNew, name) : s;
	// The name too: what crashed next may be the vfs.
	s = s == 0 ? folder.session().sync(me, f.number, false) : s;
	(void)folder.close_file(me, f);
	if (s != 0) {
		(void)folder.remove(me, kNew);
	}
	return s;
}

} // namespace

bool to_file(const Report& r, service::Text& path)
{
	alignas(Folder) static constinit char memory[sizeof(Folder)]{};
	const Caller me = service::me();
	auto* const folder = new (memory) Folder(kFolder, 0700, kPatience);
	bool ok = folder->open(me) == 0;
	if (ok) {
		service::TextOf<KAOS_FS_NAME_MAX> name;
		write_name(name, r);
		path << kFolder << "/" << name.view();
		ok = put(*folder, me, r, {name.data(), name.size()}) == 0;
		prune(*folder, me, {name.data(), name.size()});
	}
	folder->~Folder();
	return ok;
}

} // namespace kaos::debug
