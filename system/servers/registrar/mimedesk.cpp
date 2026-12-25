// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "mimedesk.hpp"

#include "launch.hpp"
#include "requests.hpp"

#include <StorageDefs.h>
#include <TypeConstants.h>
#include <algorithm>
#include <kaos/fs/protocol.h>
#include <kaos/service/service.hpp>

namespace kaos::registrar {

namespace {

constexpr int32 kPriority = 10;
constexpr size_t kJobsMax = 256, kWatchersMax = 1024, kValueMax = size_t{1} << 20;
constexpr size_t kTypesMax = 16'384;
constexpr uint32_t kDepthMax = 64;
constexpr const char* kClaimsFile = "/var/lib/registrar/claims";
constexpr size_t kClaimsFileMax = size_t{16} << 20;
constexpr const char* kFileType = "BEOS:TYPE";
constexpr uint32_t kLook = uint32_t{KAOS_FS_READ} | KAOS_FS_READ_ATTR;

// The BeBook's B_META_MIME_CHANGED, and what of a type has changed.
constexpr uint32 kMimeChanged = 'MMCH';
constexpr uint32 kCreated = 0x100, kDeleted = 0x200;
constexpr struct {
	const char* which;
	uint32 bit;
} kChanges[] = {
    {"META:ICON", 0x1},         {"META:PREF_APP", 0x2},     {"META:ATTR_INFO", 0x4},
    {"META:EXTENS", 0x8},       {"META:S:DESC", 0x10},      {"META:L:DESC", 0x20},
    {"META:SNIFF_RULE", 0x400}, {"META:FILE_TYPES", 0x800},
};

// Others make claims (§4.8).
bool writes_all(const Asking& who)
{
#ifdef KAOS_REGISTRAR_FLAW_ALL_TYPES
	return who.team != 0;
#else
	return who.service || who.grants.trusted() || who.grants.has(policy::Grant::SystemMime);
#endif
}

std::string place(mime::Layer layer)
{
	switch (layer) {
	case mime::Layer::User:
		return "/home/config/settings/mime_db/";
	case mime::Layer::System:
		return "/system/data/mime_db/";
	case mime::Layer::Claims:
		break;
	}
	return "/var/lib/registrar/mime_claims/";
}

} // namespace

// ---- The files ----------------------------------------------------------------------------------

status_t FileStore::read(mime::Layer layer, const std::string& type, const char* which,
                         mime::Value& out) const
{
	OpenFile f;
	uint32_t kind = 0;
	if (files_.open(place(layer) + type, KAOS_FS_READ_ATTR, f) != B_OK) {
		return B_ENTRY_NOT_FOUND;
	}
	const status_t r = files_.attribute(f, which, kValueMax, out.data, &kind);
	out.type = kind;
	return r == B_OK ? B_OK : B_ENTRY_NOT_FOUND;
}

status_t FileStore::write(mime::Layer layer, const std::string& type, const char* which,
                          const mime::Value& value)
{
	OpenFile f;
	if (const status_t r = make(layer, type); r != B_OK) {
		return r;
	}
	const status_t r = files_.open(place(layer) + type, KAOS_FS_WRITE_ATTR, f);
	return r == B_OK ? files_.set_attribute(f, which, value.type, value.data) : r;
}

status_t FileStore::remove(mime::Layer layer, const std::string& type, const char* which)
{
	OpenFile f;
	const status_t r = files_.open(place(layer) + type, KAOS_FS_WRITE_ATTR, f);
	return r == B_OK ? files_.remove_attribute(f, which) : r;
}

// A supertype is a directory, and its types are in it.
status_t FileStore::make(mime::Layer layer, const std::string& type)
{
	const std::string above = mime::supertype(type);
	if (above.empty()) {
		return files_.make_directory(place(layer) + type);
	}
	const std::string path = place(layer) + type;
	if (files_.has_name(path)) {
		return B_OK;
	}
	if (const status_t r = files_.make_directory(place(layer) + above); r != B_OK) {
		return r;
	}
	OpenFile f;
	return files_.open(path, KAOS_FS_WRITE, f, KAOS_FS_WALK_CREATE);
}

status_t FileStore::unmake(mime::Layer layer, const std::string& type)
{
	const std::string path = place(layer) + type;
	if (!mime::supertype(type).empty()) {
		return files_.remove(path);
	}
	// Its types are not it: it loses what it says itself, and its directory if that is empty.
	for (const char* const which : {"META:TYPE", "META:PPATH"}) {
		(void)remove(layer, type, which);
	}
	for (const auto& c : kChanges) {
		(void)remove(layer, type, c.which);
	}
	(void)files_.remove(path);
	return B_OK;
}

bool FileStore::has(mime::Layer layer, const std::string& type) const
{
	return files_.has_name(place(layer) + type);
}

std::vector<std::string> FileStore::types() const
{
	std::vector<std::string> out;
	std::string checked;
	for (const mime::Layer layer : {mime::Layer::User, mime::Layer::System, mime::Layer::Claims}) {
		for (const std::string& above : files_.directories(place(layer))) {
			out.push_back(above);
			for (const std::string& below : files_.files(place(layer) + above)) {
				if (std::string type = above;
				    mime::check_type(type.append("/").append(below), checked) && checked == type &&
				    out.size() < kTypesMax) {
					out.push_back(std::move(type));
				}
			}
		}
	}
	std::ranges::sort(out);
	const auto twice = std::ranges::unique(out);
	out.erase(twice.begin(), twice.end());
	return out;
}

// ---- Its threads --------------------------------------------------------------------------------

bool MimeDesk::Queue::put(Job&& job)
{
	{
		const Hold hold(lock);
		if (jobs.size() >= kJobsMax) {
			return false;
		}
		jobs.push_back(std::move(job));
	}
	(void)__atomic_fetch_add(&turn, 1, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&turn), 1);
	return true;
}

MimeDesk::Job MimeDesk::Queue::take()
{
	for (;;) {
		const uint32_t seen = __atomic_load_n(&turn, __ATOMIC_ACQUIRE);
		{
			const Hold hold(lock);
			if (!jobs.empty()) {
				Job job = std::move(jobs.front());
				jobs.pop_front();
				return job;
			}
		}
		(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&turn), seen, 0);
	}
}

void MimeDesk::open()
{
	std::string text;
	BMessage claims;
	if (s_.files.read(kClaimsFile, kClaimsFileMax, text) == B_OK &&
	    claims.Unflatten(text.data(), ssize_t(text.size())) == B_OK) {
		database_.from(claims);
	}
	database_.sweep([&](const std::string& path) { return s_.files.has_name(path); });
}

void MimeDesk::run()
{
	start_thread(write, reinterpret_cast<uint64_t>(this), kPriority, "mime");
	start_thread(look, reinterpret_cast<uint64_t>(this), kPriority, "mime update");
}

void MimeDesk::serve(std::unique_ptr<BMessage> request, const Asking& who)
{
	Queue& queue = request->what == kMimeUpdate ? looks_ : writes_;
	Job job{.request = std::move(request), .who = who};
	if (!queue.put(std::move(job))) { // then it was not taken
		BMessage reply(B_REPLY);
		(void)reply.AddInt32("error", B_BUSY);
		// NOLINTNEXTLINE(bugprone-use-after-move)
		(void)job.request->SendReply(&reply, static_cast<BHandler*>(nullptr), bigtime_t{0});
	}
}

void MimeDesk::write(uint64_t desk)
{
	MimeDesk& d = *reinterpret_cast<MimeDesk*>(desk);
	for (;;) {
		const Job job = d.writes_.take();
		BMessage reply(B_REPLY);
		d.change(*job.request, job.who, reply);
		(void)job.request->SendReply(&reply, static_cast<BHandler*>(nullptr), bigtime_t{0});
	}
}

void MimeDesk::look(uint64_t desk)
{
	MimeDesk& d = *reinterpret_cast<MimeDesk*>(desk);
	for (;;) {
		const Job job = d.looks_.take();
		BMessage reply(B_REPLY);
		(void)reply.AddInt32("error", d.update(*job.request, job.who));
		(void)job.request->SendReply(&reply, static_cast<BHandler*>(nullptr), bigtime_t{0});
	}
}

// ---- Changes ------------------------------------------------------------------------------------

// A program as policy knows it. False: it is none that the registrar started.
bool MimeDesk::claimant(const Asking& who, mime::Claimant& out)
{
	const Hold hold(s_.lock);
	const Entry* const e = s_.roster.by_team(who.team);
	if (e == nullptr || e->folder.empty()) {
		return false;
	}
	out = {.folder = e->folder,
	       .signature = e->signature,
	       .place = place_of(e->path),
	       .path = e->path,
	       .file_types = e->file_types};
	return true;
}

void MimeDesk::change(const BMessage& message, const Asking& who, BMessage& reply)
{
	status_t status = B_BAD_VALUE;
	std::string type;
	const bool all = writes_all(who);
	const bool named = mime::check_type(message.GetString("type", ""), type);
	switch (message.what) {
	case kMimeSet:
	case kMimeUnset:
		status = named ? set(message, who, type) : B_BAD_VALUE;
		break;
	case kMimeInstall:
	case kMimeDelete:
		if (!named) {
			break;
		}
		if (!all) { // a claim makes its type by itself
			status = B_NOT_ALLOWED;
			break;
		}
		status = message.what == kMimeInstall ? database_.install(type) : database_.uninstall(type);
		if (status == B_OK) {
			changed(type, message.what == kMimeInstall ? kCreated : kDeleted);
		}
		break;
	case kMimeFindApp: {
		entry_ref ref;
		std::string signature;
		status = s_.launches == nullptr ? status_t{B_NOT_SUPPORTED}
		                                : s_.launches->find(message, who, ref, signature);
		if (status == B_OK) {
			(void)reply.AddRef("ref", &ref);
			(void)reply.AddString("signature", signature.c_str());
		}
		break;
	}
	default:
		status = watch(message, who);
		break;
	}
	(void)reply.AddInt32("error", status);
}

status_t MimeDesk::set(const BMessage& message, const Asking& who, const std::string& type)
{
	const mime::Attribute* const a = mime::find_attribute(message.GetString("which", ""));
	if (a == nullptr) {
		return B_BAD_VALUE;
	}
	mime::Value value;
	if (message.what == kMimeSet) {
		const void* data = nullptr;
		ssize_t size = 0;
		type_code is = 0;
		if (message.GetInfo("data", &is) != B_OK ||
		    message.FindData("data", is, &data, &size) != B_OK || size > ssize_t(kValueMax)) {
			return B_BAD_VALUE;
		}
		value = {is, std::string(static_cast<const char*>(data), size_t(size))};
	}
	status_t status = B_OK;
	if (writes_all(who)) {
		status = message.what == kMimeSet ? database_.set(type, a->name, value)
		                                  : database_.unset(type, a->name);
	} else {
		mime::Claimant program;
		if (!claimant(who, program)) {
			return B_NOT_ALLOWED;
		}
		status = message.what == kMimeSet ? database_.claim(program, type, a->name, value)
		                                  : database_.withdraw(program, type, a->name);
		if (status == B_OK) {
			write_claims();
		}
	}
	if (status == B_OK) {
		for (const auto& c : kChanges) {
			if (std::string_view(c.which) == a->name) {
				changed(type, c.bit);
			}
		}
	}
	return status;
}

void MimeDesk::write_claims()
{
	BMessage claims;
	if (database_.to(claims) != B_OK) {
		return;
	}
	std::string flat(size_t(claims.FlattenedSize()), '\0');
	if (claims.Flatten(flat.data(), ssize_t(flat.size())) != B_OK ||
	    s_.files.replace(kClaimsFile, flat, false) != B_OK) {
		log("the claims of the MIME database cannot be written");
	}
}

status_t MimeDesk::watch(const BMessage& message, const Asking& who)
{
	Watcher w{.team = who.team, .target = {}};
	(void)message.FindMessenger("target", &w.target);
	const auto same = [&](const Watcher& x) { return x.target == w.target; };
	if (message.what == kMimeStopWatching) {
		return std::erase_if(watchers_, same) != 0 ? B_OK : B_BAD_VALUE;
	}
	std::erase_if(watchers_, [&](const Watcher& x) { return same(x) || !x.target.IsValid(); });
	if (!w.target.IsValid() || watchers_.size() >= kWatchersMax) {
		return w.target.IsValid() ? B_NO_MEMORY : B_BAD_VALUE;
	}
	watchers_.push_back(std::move(w));
	return B_OK;
}

void MimeDesk::changed(const std::string& type, uint32 which)
{
	{
		const Hold hold(kinds_lock_);
		kinds_ = nullptr;
		kinds_age_++;
	}
	for (const Watcher& w : watchers_) {
		BMessage notice(kMimeChanged);
		(void)notice.AddString("be:type", type.c_str());
		(void)notice.AddInt32("be:which", int32(which));
		(void)w.target.SendMessage(&notice, static_cast<BHandler*>(nullptr), bigtime_t{0});
	}
}

// ---- What a file is -----------------------------------------------------------------------------

std::shared_ptr<const MimeDesk::Kinds> MimeDesk::kinds()
{
	uint32_t age = 0;
	{
		const Hold hold(kinds_lock_);
		if (kinds_ != nullptr) {
			return kinds_;
		}
		age = kinds_age_;
	}
	auto fresh = std::make_shared<Kinds>();
	for (const std::string& type : store_.types()) {
		if (mime::Kind k = database_.kind(type); !k.rule.groups.empty() || !k.extensions.empty()) {
			fresh->push_back(std::move(k));
		}
	}
	const Hold hold(kinds_lock_);
	if (age == kinds_age_) { // else it has changed meanwhile, and the next one reads it again
		kinds_ = fresh;
	}
	return fresh;
}

std::string MimeDesk::guess(const OpenFile& file, std::string_view name)
{
	if ((file.info.mode & 0170000) == 0040000) {
		return "application/x-vnd.be-directory";
	}
	std::string start;
	(void)s_.files.read(file, 0, sniff::kReach, start);
	return mime::guess(*kinds(), name, std::as_bytes(std::span(start)));
}

// Only what the sender could do itself: the attributes are written by its own capability.
status_t MimeDesk::update(const BMessage& message, const Asking& who)
{
	entry_ref ref;
	OpenFile file;
	(void)message.FindRef("ref", &ref);
	constexpr uint32_t kRights = kLook | KAOS_FS_WRITE_ATTR;
	status_t r = B_NOT_ALLOWED;
	if (ref.cap != nullptr) {
		r = s_.files.open(ref, kRights, file);
	} else if (who.service || who.grants.trusted()) {
		r = s_.files.open_by_numbers(ref, kRights, file);
	}
	return r == B_OK ? update(file, ref.name == nullptr ? "" : ref.name,
	                          message.GetBool("recursive", false),
	                          message.GetInt32("force", 0) == 2, kDepthMax) // B_UPDATE_..._ALL
	                 : r;
}

status_t MimeDesk::update(OpenFile& file, const std::string& name, bool recursive, bool force,
                          uint32_t depth)
{
	std::string text;
	status_t status = B_OK;
	if (force || s_.files.attribute(file, kFileType, B_MIME_TYPE_LENGTH, text) != B_OK) {
		text = guess(file, name);
		text.push_back('\0');
		status = s_.files.set_attribute(file, kFileType, B_MIME_STRING_TYPE, text);
	}
	if (!recursive || depth == 0 || (file.info.mode & 0170000) != 0040000) {
		return status;
	}
	for (const bool directories : {false, true}) {
		for (const std::string& each :
		     directories ? s_.files.directories(file) : s_.files.files(file)) {
			OpenFile below;
			const status_t r = s_.files.open_in(file, each, kLook | KAOS_FS_WRITE_ATTR, below);
			const status_t s = r == B_OK ? update(below, each, true, force, depth - 1) : r;
			status = status == B_OK ? s : status; // the first error, and the others go on
		}
	}
	return status;
}

} // namespace kaos::registrar
