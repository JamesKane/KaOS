// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "papers.hpp"

#include "../../kits/app/message/caps.hpp"
#include "launch.hpp"
#include "requests.hpp"

#include <StorageDefs.h>
#include <kaos/fs/protocol.h>

namespace kaos::registrar {

namespace {

constexpr const char* kRecentFile = "/home/config/settings/recent";
constexpr size_t kFileMax = size_t{4} << 20;
constexpr int32 kPriority = 10;
constexpr uint32 kAppStarted = 'RGas'; // the registrar's own: `path`, `signature`
constexpr uint32_t kAll =
    uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE | KAOS_FS_READ_ATTR | KAOS_FS_WRITE_ATTR;

} // namespace

void Papers::open()
{
	std::string text;
	BMessage file;
	if (s_.files.read(kRecentFile, kFileMax, text) == B_OK &&
	    file.Unflatten(text.data(), ssize_t(text.size())) == B_OK) {
		(void)recents_.from(file);
	}
}

void Papers::run()
{
	start_thread(work, reinterpret_cast<uint64_t>(this), kPriority, "papers");
}

void Papers::serve(std::unique_ptr<BMessage> request, const Asking& who)
{
	jobs_.put({.request = std::move(request), .who = who});
}

void Papers::launched(const Entry& app)
{
	if (app.path.empty() || (app.flags & (kBackground | kArgvOnly | kService)) != 0) {
		return;
	}
	auto note = std::make_unique<BMessage>(kAppStarted);
	(void)note->AddString("path", app.path.c_str());
	(void)note->AddString("signature", app.signature.c_str());
	jobs_.put({.request = std::move(note), .who = {}});
}

void Papers::work(uint64_t papers)
{
	Papers& p = *reinterpret_cast<Papers*>(papers);
	for (;;) {
		const Job job = p.jobs_.take();
		const BMessage& m = *job.request;
		if (m.what == kAppStarted) {
			OpenFile f;
			const char* const path = m.GetString("path", "");
			if (p.s_.files.open(path, KAOS_FS_READ_ATTR, f) == B_OK) {
				p.recents_.add(2, {.path = path,
				                   .node = int64(f.info.ino),
				                   .made = int64(f.info.created),
				                   .folder = {},
				                   .signature = m.GetString("signature", ""),
				                   .type = {},
				                   .rights = kAll});
				p.write();
			}
			continue;
		}
		BMessage reply(B_REPLY);
		const status_t status = m.what == kAddRecent   ? p.add(m, job.who)
		                        : m.what == kGetRecent ? p.list(m, job.who, reply)
		                                               : p.change_policy(m, job.who, reply);
		job.reply(reply, status);
	}
}

std::string Papers::folder_of(const Asking& who)
{
	const Hold hold(s_.lock);
	const Entry* const e = s_.roster.by_team(who.team);
	return e == nullptr ? std::string() : e->folder;
}

// ---- Recent documents ---------------------------------------------------------------------------

status_t Papers::add(const BMessage& message, const Asking& who)
{
	const int32 kind = message.GetInt32("kind", -1);
	entry_ref ref;
	(void)message.FindRef("ref", &ref);
	Recent r{.path = {},
	         .node = 0,
	         .made = 0,
	         .folder = folder_of(who),
	         .signature = {},
	         .type = {},
	         .rights = 0};
	if (kind < 0 || kind >= kRecentKinds) {
		return B_BAD_VALUE;
	}
	if (r.folder.empty()) {
		return B_NOT_ALLOWED; // it is no application
	}
	// Else a program could add any name, and have it opened by GET_RECENT.
	OpenFile file;
	status_t status = B_NOT_ALLOWED;
	if (ref.cap != nullptr) {
		status = s_.files.open_whole(ref, file);
		r.rights = file.info.rights & ~uint32_t{KAOS_FS_EXPORT};
	}
#ifdef KAOS_REGISTRAR_FLAW_REF_IDS
	else if (true) {
#else
	else if (who.grants.trusted()) {
#endif
		status = s_.files.open_by_numbers(ref, KAOS_FS_READ_ATTR, file);
		r.rights = kAll;
	}
	if (status != B_OK) {
		return status;
	}
	if (status = s_.files.path_of(file, r.path); status != B_OK) {
		return status;
	}
	r.node = int64(file.info.ino);
	r.made = int64(file.info.created);
	std::string text;
	if ((r.rights & KAOS_FS_READ_ATTR) != 0 &&
	    s_.files.attribute(file, "BEOS:TYPE", B_MIME_TYPE_LENGTH, text) == B_OK) {
		r.type = text.c_str(); // without its NUL
	}
	r.signature = policy::checked_signature(message.GetString("signature", ""));
	recents_.add(kind, std::move(r));
	write();
	return B_OK;
}

status_t Papers::list(const BMessage& message, const Asking& who, BMessage& reply)
{
	const std::string folder = folder_of(who);
	const bool all = who.grants.trusted();
	if (!all && folder.empty()) {
		return B_NOT_ALLOWED;
	}
	Recents::Wanted wanted;
	wanted.folder = all ? nullptr : &folder;
	wanted.signature = policy::checked_signature(message.GetString("signature", ""));
	const char* type = nullptr;
	for (int32 i = 0; message.FindString("type", i, &type) == B_OK; i++) {
		wanted.types.emplace_back(type);
	}
	int32 left = message.GetInt32("max", 0);
	for (const Recent& r : recents_.list(message.GetInt32("kind", -1), wanted)) {
		if (left <= 0) {
			break;
		}
		OpenFile f, above;
		Exported e;
		const size_t slash = r.path.rfind('/');
		if (s_.files.open(r.path, r.rights | KAOS_FS_EXPORT, f, KAOS_FS_WALK_NO_FOLLOW) != B_OK ||
		    s_.files.open(slash == 0 ? "/" : r.path.substr(0, slash), 0, above) != B_OK) {
			continue; // it is gone, or its volume
		}
		// Another file may have the name by now, and that one was never the program's.
		if (!all && (int64(f.info.ino) != r.node || int64(f.info.created) != r.made)) {
			continue;
		}
		entry_ref ref(dev_t(f.fid.volume), ino_t(above.info.ino), r.path.substr(slash + 1).c_str());
		if (s_.files.give(f, r.rights | KAOS_FS_EXPORT, e) != B_OK) {
			continue;
		}
		ref.cap = new BPrivate::SharedHandle(e.badge);
		if (const status_t s = reply.AddRef("ref", &ref); s != B_OK) {
			return s;
		}
		left--;
	}
	return B_OK;
}

void Papers::write()
{
	BMessage file;
	if (recents_.to(file) != B_OK) {
		return;
	}
	std::string flat(size_t(file.FlattenedSize()), '\0');
	if (file.Flatten(flat.data(), ssize_t(flat.size())) != B_OK ||
	    s_.files.replace(kRecentFile, flat, false) != B_OK) {
		if (!told_) {
			told_ = true;
			log("the recent documents cannot be written");
		}
	}
}

// ---- The policy ---------------------------------------------------------------------------------

status_t Papers::change_policy(const BMessage& message, [[maybe_unused]] const Asking& who,
                               BMessage& reply)
{
#ifndef KAOS_REGISTRAR_FLAW_ANY_POLICY
	if (!who.grants.trusted() && !who.grants.has(policy::Grant::SystemPolicy)) {
		return B_NOT_ALLOWED; // no service either
	}
#endif
	return s_.launches == nullptr ? status_t{B_NOT_SUPPORTED}
	                              : s_.launches->change_policy(message, reply);
}

} // namespace kaos::registrar
