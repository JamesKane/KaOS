// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "desk.hpp"

#include "launch.hpp"
#include "mimedesk.hpp"
#include "papers.hpp"
#include "shutdown.hpp"

#include <AppDefs.h>
#include <StorageDefs.h>
#include <algorithm>
#include <kaos/abi/calls.h>
#include <kaos/abi/structs.h>
#include <kaos/messenger.h>
#include <kaos/service/protocol.h>
#include <kaos/service/service.hpp>

namespace kaos::registrar {

namespace {

constexpr uint32 kTick = '_RGt'; // from itself alone
constexpr bigtime_t kPasteWait = 100'000;
constexpr ssize_t kClipboardMax = ssize_t{64} * 1024 * 1024;
constexpr size_t kClipsMax = 256, kWatchersMax = 4096, kPastesMax = 256;
constexpr const char* kSystemClip = "system";

std::string text_of(const BMessage& m, const char* name)
{
	const char* text = nullptr;
	return m.FindString(name, &text) == B_OK && text != nullptr ? text : "";
}

// §3.3. The ref opens nothing: it has names and numbers alone.
BMessage about(const Entry& e)
{
	BMessage info;
	(void)info.AddInt64("team", int64(e.team));
	(void)info.AddInt64("thread", int64(e.thread));
	(void)info.AddUInt32("flags", e.flags);
	(void)info.AddString("signature", e.signature.c_str());
	(void)info.AddRef("ref", &e.ref);
	(void)info.AddInt64("launched", e.launched);
	(void)info.AddInt32("state", int32(e.state));
	return info;
}

// It does not wait: a watcher whose queue is full misses this one (§7). False: nobody is there.
bool send(const BMessenger& to, BMessage& message)
{
	const status_t s = to.SendMessage(&message, static_cast<BHandler*>(nullptr), bigtime_t{0});
	return s == B_OK || s == B_WOULD_BLOCK || s == B_TIMED_OUT;
}

} // namespace

RosterDesk::RosterDesk(Server& server) : BLooper("registrar", B_DISPLAY_PRIORITY), s_(server)
{
}

bool RosterDesk::who(const BMessage& message, Asking& out)
{
	const BPrivate::MessageOrigin from = BPrivate::message_origin(message);
	if (from.origin != BPrivate::Origin::grant) {
		return false;
	}
	const Hold hold(s_.lock);
	const auto door = s_.doors.find(from.cookie);
	if (door == s_.doors.end()) {
		return false;
	}
	out.door = from.cookie;
	out.badge = door->second.badge;
	out.team = door->second.team;
	if (const auto t = s_.teams.find(door->second.badge); t != s_.teams.end()) {
		out.service = t->second.service;
		out.grants = t->second.grants;
	}
	return true;
}

// A kit's own thread reads the message: every request goes through here, whatever handler it names.
void RosterDesk::DispatchMessage(BMessage* message, BHandler* handler)
{
	const BPrivate::MessageOrigin from = BPrivate::message_origin(*message);
	if (from.origin == BPrivate::Origin::system && message->what == BPrivate::kGrantGone) {
		door_gone(uint64_t(message->GetInt64("cookie", 0)));
		return;
	}
	if (from.origin == BPrivate::Origin::local) {
		if (message->what == kTick) {
			pastes(false);
			return;
		}
		if (message->what == kSomeAppQuit) { // the launches saw it end
			tell(kWatchQuit, *message);
			return;
		}
		BLooper::DispatchMessage(message, handler);
		return;
	}
	Asking asking;
	const Request* const request = find_request(message->what);
	BMessage reply(B_REPLY);
	if (!who(*message, asking) || request == nullptr || check(*message, *request) != B_OK) {
		(void)reply.AddInt32("error", B_BAD_VALUE);
		(void)message->SendReply(&reply, static_cast<BHandler*>(nullptr), bigtime_t{0});
		return;
	}
	serve(*message, asking);
}

void RosterDesk::serve(BMessage& message, const Asking& who)
{
	BMessage reply(B_REPLY);
	status_t status = B_OK;
	switch (message.what) {
	case kRegister:
		status = enroll(message, who, reply);
		break;
	case kUnregister: {
		const Hold hold(s_.lock);
		status = s_.roster.unregister(who.team) ? B_OK : B_BAD_VALUE;
		break;
	}
	case kGetInfo:
		status = info(message, reply);
		break;
	case kGetList: {
		const std::string signature = text_of(message, "signature");
		const Hold hold(s_.lock);
		for (const Entry* const e : s_.roster.all()) {
			if (signature.empty() || (e->found && e->signature == signature)) {
				(void)reply.AddInt64("team", int64(e->team));
			}
		}
		break;
	}
	case kGetMessenger:
		status = messenger(message, who, reply);
		break;
	case kBroadcast:
		status = broadcast(message, who);
		break;
	case kStartWatching: {
		Watcher w{.team = who.team, .target = {}, .events = message.GetUInt32("events", 0)};
		(void)message.FindMessenger("target", &w.target);
		std::erase_if(watchers_, [&](const Watcher& x) { return x.target == w.target; });
		status = !w.target.IsValid()                ? B_BAD_VALUE
		         : watchers_.size() >= kWatchersMax ? B_NO_MEMORY
		                                            : B_OK;
		if (status == B_OK) {
			watchers_.push_back(std::move(w));
		}
		break;
	}
	case kStopWatching: {
		BMessenger target;
		(void)message.FindMessenger("target", &target);
		status = std::erase_if(watchers_, [&](const Watcher& x) { return x.target == target; }) != 0
		             ? B_OK
		             : B_BAD_VALUE;
		break;
	}
	case kActiveApp:
		(void)active(message, who);
		return; // nobody waits for an answer
	case kClipRead:
	case kClipWrite:
	case kClipCount:
	case kClipStartWatching:
	case kClipStopWatching:
		if (clip(message, who, reply, status)) {
			return;
		}
		break;
	case kLaunch:
		if (s_.launches == nullptr) {
			status = B_NOT_SUPPORTED; // there are no files, or no loader
			break;
		}
		if (s_.shutdown->under_way()) {
			status = B_SHUTTING_DOWN;
			break;
		}
		s_.launches->launch(std::unique_ptr<BMessage>(DetachCurrentMessage()), who);
		return;
	case kMimeSet:
	case kMimeUnset:
	case kMimeInstall:
	case kMimeDelete:
	case kMimeUpdate:
	case kMimeFindApp:
	case kMimeStartWatching:
	case kMimeStopWatching:
		if (s_.mime == nullptr) {
			status = B_NOT_SUPPORTED;
			break;
		}
		s_.mime->serve(std::unique_ptr<BMessage>(DetachCurrentMessage()), who);
		return;
	case kAddRecent:
	case kGetRecent:
	case kPolicy:
		if (s_.papers == nullptr) {
			status = B_NOT_SUPPORTED;
			break;
		}
		s_.papers->serve(std::unique_ptr<BMessage>(DetachCurrentMessage()), who);
		return;
	case kShutDown:
	case kForceQuit:
	case kWithdraw:
		s_.shutdown->serve(std::unique_ptr<BMessage>(DetachCurrentMessage()), who);
		return;
	default: // ACTIVATE is the app_server's to decide, and there is none yet
		status = B_NOT_SUPPORTED;
		break;
	}
	(void)reply.AddInt32("error", status);
	(void)message.SendReply(&reply, static_cast<BHandler*>(nullptr), bigtime_t{0});
}

// ---- Who runs -----------------------------------------------------------------------------------

status_t RosterDesk::enroll(const BMessage& message, const Asking& who, BMessage& reply)
{
	Roster::Registering r;
	r.signature = policy::checked_signature(text_of(message, "signature"));
	r.flags = message.GetUInt32("flags", 0);
	uint64 thread = 0; // the message's to close
	kaos_thread_info info{};
	if (r.signature.empty() || message.FindMessenger("messenger", &r.messenger) != B_OK ||
	    message.FindHandle("thread", &thread) != B_OK ||
	    kcall(KAOS_SYS_THREAD_INFO, thread, reinterpret_cast<uint64_t>(&info)).status != KAOS_OK) {
		return B_BAD_VALUE;
	}
	(void)message.FindMessenger("leash", &r.leash);
	r.team = info.domain_koid;
	r.thread = info.koid;
	const kaos_koid_t team = r.team;
	Roster::Registered done;
	Entry copy;
	BMessenger to = r.messenger;
	{
		const Hold hold(s_.lock);
		const auto door = s_.doors.find(who.door);
		if (door == s_.doors.end()) {
			return B_BAD_VALUE;
		}
		r.badge = door->second.badge;
		done = s_.roster.enroll(std::move(r), system_time());
		if (done.status == B_OK) {
			// What comes through this door is that team's now, and its end is the door's.
			door->second.team = team;
			copy = *s_.roster.by_id(done.id);
		}
	}
	if (done.status == B_ALREADY_RUNNING) {
		(void)reply.AddInt64("other", int64(done.other));
	}
	if (done.status != B_OK) {
		return done.status;
	}
	(void)reply.AddInt64("team", int64(team));
	if (done.fresh) {
		tell(kWatchLaunched, notice_of(kSomeAppLaunched, copy));
		if (s_.papers != nullptr) {
			s_.papers->launched(copy);
		}
	}
	for (BMessage& m : done.queue) {
		(void)send(to, m);
	}
	return B_OK;
}

void RosterDesk::door_gone(uint64_t cookie)
{
	Entry over;
	bool ended = false;
	kaos_koid_t team = 0;
	{
		const Hold hold(s_.lock);
		const auto door = s_.doors.find(cookie);
		if (door == s_.doors.end()) {
			return;
		}
		const Server::Door d = door->second;
		s_.doors.erase(door);
		if (const auto t = s_.teams.find(d.badge); t != s_.teams.end() && t->second.doors != 0) {
			t->second.doors--;
		}
		team = d.team;
		// A spawned team has no Domain here: the last of its doors is its end (§4.2).
		const bool last = std::ranges::none_of(
		    s_.doors, [&](const auto& other) { return other.second.team == d.team; });
		const Entry* const e = last ? s_.roster.by_team(d.team) : nullptr;
		if (e != nullptr && e->spawned && e->alive()) {
			over = *e;
			ended = true;
			(void)s_.roster.ended(d.team, false, system_time());
		}
	}
	if (ended) {
		tell(kWatchQuit, notice_of(kSomeAppQuit, over));
	}
	std::erase_if(watchers_,
	              [&](const Watcher& w) { return w.team == team && !w.target.IsValid(); });
}

status_t RosterDesk::info(const BMessage& message, BMessage& reply)
{
	const Hold hold(s_.lock);
	const Entry* e = nullptr;
	if (message.HasInt64("team")) {
		e = s_.roster.by_team(kaos_koid_t(message.GetInt64("team", 0)));
	} else if (message.HasString("signature")) {
		e = s_.roster.by_signature(policy::checked_signature(text_of(message, "signature")));
	} else if (message.HasBool("active")) {
		e = s_.roster.by_team(active_);
	} else {
		entry_ref ref;
		(void)message.FindRef("ref", &ref);
		for (const Entry* const each : s_.roster.all()) {
			if (each->ref == ref) {
				e = each;
				break;
			}
		}
	}
	if (e == nullptr || !e->alive()) {
		return message.HasInt64("team") ? B_BAD_TEAM_ID : B_ERROR;
	}
	const BMessage all = about(*e);
	return reply.AddMessage("info", &all);
}

// HLD-03 §4.4.5: a messenger is a right, so policy says who gets another program's.
status_t RosterDesk::messenger(const BMessage& message, const Asking& who, BMessage& reply)
{
	const Hold hold(s_.lock);
	const Entry* const e =
	    message.HasInt64("team")
	        ? s_.roster.by_team(kaos_koid_t(message.GetInt64("team", 0)))
	        : s_.roster.by_signature(policy::checked_signature(text_of(message, "signature")));
	if (e == nullptr || e->state != State::Running || !e->messenger.IsValid()) {
		return message.HasInt64("team") ? B_BAD_TEAM_ID : B_NAME_NOT_FOUND;
	}
	if (e->team != who.team && !who.service && !who.grants.trusted() &&
	    !(e->found && who.grants.may_script(e->signature))) {
		return B_PERMISSION_DENIED;
	}
	return reply.AddMessenger("messenger", e->messenger);
}

status_t RosterDesk::broadcast(const BMessage& message, const Asking& who)
{
	BMessage all;
	BMessenger back;
	(void)message.FindMessage("message", &all);
	(void)message.FindMessenger("reply_to", &back);
	const bool everyone =
	    who.service || who.grants.trusted() || who.grants.has(policy::Grant::ScriptAny);
	std::vector<BMessenger> to;
	{
		const Hold hold(s_.lock);
		for (const Entry* const e : s_.roster.all()) {
			if (e->state == State::Running && (e->flags & kArgvOnly) == 0 &&
			    (everyone || e->team == who.team) && e->messenger.IsValid()) {
				to.push_back(e->messenger);
			}
		}
	}
	for (const BMessenger& m : to) {
		(void)m.SendMessage(&all, back, bigtime_t{0});
	}
	return B_OK;
}

BMessage notice_of(uint32 what, const Entry& about)
{
	BMessage notice(what);
	(void)notice.AddString("mime_sig", about.signature.c_str());
	(void)notice.AddInt64("team", int64(about.team));
	(void)notice.AddInt64("thread", int64(about.thread));
	(void)notice.AddUInt32("flags", about.flags);
	(void)notice.AddRef("ref", &about.ref);
	return notice;
}

void RosterDesk::tell(uint32 event, const BMessage& notice)
{
	BMessage copy(notice);
	std::erase_if(watchers_, [&](const Watcher& w) {
		return (w.events & event) != 0 && !send(w.target, copy);
	});
}

bool RosterDesk::is_app_server(const Asking& who)
{
	if (!who.service) {
		return false;
	}
	const Caller c = me();
	c.words[0] = who.team & KAOS_BADGE_INIT_HOLDER;
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
	                                         KAOS_INIT_SERVICE, kaos_meta(1, 0), 0, 0);
	constexpr std::string_view kName = "app_server";
	return r.status == KAOS_OK && r.r1 == KAOS_INIT_DONE && c.words[5] == kName.size() &&
	       std::memcmp(&c.words[6], kName.data(), kName.size()) == 0;
}

status_t RosterDesk::active(const BMessage& message, const Asking& who)
{
	const int64 serial = message.GetInt64("serial", 0);
	if (!is_app_server(who) || serial <= serial_) {
		return B_NOT_ALLOWED;
	}
	serial_ = serial;
	active_ = kaos_koid_t(message.GetInt64("team", 0));
	Entry now;
	{
		const Hold hold(s_.lock);
		if (const Entry* const e = s_.roster.by_team(active_); e != nullptr) {
			now = *e;
		}
	}
	if (now.team != 0) {
		tell(kWatchActivated, notice_of(kSomeAppActivated, now));
	}
	pastes(true);
	return B_OK;
}

// ---- Clipboards (§4.8) --------------------------------------------------------------------------

bool RosterDesk::may_read(const std::string& name, const Asking& who) const
{
	if (who.service || who.grants.trusted()) {
		return true;
	}
	if (name != kSystemClip) {
		const auto c = clips_.find(name);
		return c == clips_.end() || c->second.owner == who.team;
	}
	return (active_ != 0 && who.team == active_) || who.grants.has(policy::Grant::ClipboardRead);
}

void RosterDesk::give(const std::string& name, BMessage& reply) const
{
	const auto c = clips_.find(name);
	const BMessage none;
	const bool some = c != clips_.end() && c->second.data != nullptr;
	(void)reply.AddMessage("data", some ? c->second.data.get() : &none);
	if (some && c->second.source.IsValid()) {
		(void)reply.AddMessenger("source", c->second.source);
	}
	(void)reply.AddUInt32("count", c != clips_.end() ? c->second.count : 0);
}

bool RosterDesk::clip(BMessage& message, const Asking& who, BMessage& reply, status_t& status)
{
	const std::string name = text_of(message, "name");
	if (name.empty() || name.size() >= B_FILE_NAME_LENGTH) {
		status = B_BAD_VALUE;
		return false;
	}
	const bool mine = name == kSystemClip || may_read(name, who);
	if (message.what == kClipRead) {
		if (may_read(name, who)) {
			give(name, reply);
			return false;
		}
		if (name != kSystemClip || pastes_.size() >= kPastesMax) {
			status = B_NOT_ALLOWED;
			return false;
		}
		// The click that makes it active may be on its way.
		pastes_.push_back({.message = std::unique_ptr<BMessage>(DetachCurrentMessage()),
		                   .until = system_time() + kPasteWait});
		if (clock_ == nullptr) {
			const BMessage tick(kTick);
			clock_ = std::make_unique<BMessageRunner>(BMessenger(this), &tick, kPasteWait / 4);
		}
		return true;
	}
	if (!mine) {
		status = B_NOT_ALLOWED;
		return false;
	}
	if (!clips_.contains(name) && clips_.size() >= kClipsMax) {
		status = B_NO_MEMORY;
		return false;
	}
	if (message.what == kClipCount) {
		const auto c = clips_.find(name);
		(void)reply.AddUInt32("count", c != clips_.end() ? c->second.count : 0);
		return false;
	}
	Clip& c = clips_[name];
	c.owner = c.owner == 0 ? who.team : c.owner;
	if (message.what == kClipWrite) {
		auto data = std::make_unique<BMessage>();
		status = message.FindMessage("data", data.get());
		if (status == B_OK && data->FlattenedSize() > kClipboardMax) {
			status = B_NO_MEMORY;
		}
		if (status != B_OK) {
			return false;
		}
		c.data = std::move(data);
		c.source = BMessenger();
		(void)message.FindMessenger("source", &c.source);
		c.count++;
		(void)reply.AddUInt32("count", c.count);
		BMessage changed(kClipboardChanged);
		(void)changed.AddString("be:clipboard", name.c_str());
		std::erase_if(c.watchers, [&](const Watcher& w) { return !send(w.target, changed); });
		return false;
	}
	Watcher w{.team = who.team, .target = {}, .events = 0};
	(void)message.FindMessenger("target", &w.target);
	const size_t old =
	    std::erase_if(c.watchers, [&](const Watcher& x) { return x.target == w.target; });
	if (message.what == kClipStopWatching) {
		status = old != 0 ? B_OK : B_BAD_VALUE;
	} else if (!w.target.IsValid() || c.watchers.size() >= kWatchersMax) {
		status = B_BAD_VALUE;
	} else {
		c.watchers.push_back(std::move(w));
	}
	return false;
}

// `all`: another program is active now. Those whose time is over get an empty message.
void RosterDesk::pastes(bool all)
{
	const bigtime_t now = system_time();
	std::erase_if(pastes_, [&](Paste& p) {
		Asking asking;
		const bool known = who(*p.message, asking);
		const bool may = all && known && may_read(kSystemClip, asking);
		if (!may && p.until > now && known) {
			return false;
		}
		BMessage reply(B_REPLY);
		(void)reply.AddInt32("error", B_OK);
		if (may) {
			give(kSystemClip, reply);
		} else {
			const BMessage none;
			(void)reply.AddMessage("data", &none);
			(void)reply.AddUInt32("count", 0);
		}
		(void)p.message->SendReply(&reply, static_cast<BHandler*>(nullptr), bigtime_t{0});
		return true;
	});
	if (pastes_.empty()) {
		clock_.reset();
	}
}

} // namespace kaos::registrar
