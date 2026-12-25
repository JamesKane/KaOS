// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BRoster: each call is one message of LLD-03.4 §3.2. And BMessenger by signature.
#include "../../../servers/registrar/requests.hpp"
#include "link.hpp"

#include <Application.h>
#include <List.h>
#include <Roster.h>
#include <cstring>

using BPrivate::Link;
using BPrivate::registrar_link;
using namespace kaos::registrar;

namespace {

constexpr BRoster kRoster;

status_t name(BMessage& m, const char* field, const char* text)
{
	return text == nullptr ? status_t{B_BAD_VALUE} : m.AddString(field, text);
}
status_t name(BMessage& m, const entry_ref* ref)
{
	return ref == nullptr ? status_t{B_BAD_VALUE} : m.AddRef("ref", ref);
}

status_t info_by(const BMessage& ask, app_info* info)
{
	BMessage reply, about;
	if (info == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = registrar_link().ask(ask, reply); s != B_OK) {
		return s;
	}
	if (const status_t s = reply.FindMessage("info", &about); s != B_OK) {
		return s;
	}
	app_info out;
	out.thread = about.GetInt64("thread", -1);
	out.team = about.GetInt64("team", -1);
	out.flags = about.GetUInt32("flags", 0);
	(void)about.FindRef("ref", &out.ref);
	(void)strlcpy(out.signature, about.GetString("signature", ""), sizeof out.signature);
	*info = std::move(out);
	return B_OK;
}

// What a launch says beside what to start.
struct With {
	const BMessage* message = nullptr;
	const BList* messages = nullptr;
	int argc = 0;
	const char* const* argv = nullptr;
};
status_t launch(BMessage& m, const With& with, team_id* team)
{
	if (team != nullptr) {
		*team = -1;
	}
	status_t s = with.argc < 0 || (with.argc > 0 && with.argv == nullptr) ? B_BAD_VALUE : B_OK;
	for (int i = 0; s == B_OK && i < with.argc; i++) {
		s = name(m, "argv", with.argv[i]);
	}
	if (s == B_OK && with.message != nullptr) {
		s = m.AddMessage("message", with.message);
	}
	for (int32 i = 0; s == B_OK && with.messages != nullptr && i < with.messages->CountItems();
	     i++) {
		const auto* const each = static_cast<const BMessage*>(with.messages->ItemAt(i));
		s = each == nullptr ? status_t{B_BAD_VALUE} : m.AddMessage("message", each);
	}
	if (const std::string cwd = BPrivate::launch_directory(); s == B_OK && !cwd.empty()) {
		s = m.AddString("cwd", cwd.c_str());
	}
	if (s != B_OK) {
		return s;
	}
	BMessage reply;
	s = registrar_link().ask(m, reply, Link::Mode::once);
	if (team != nullptr) {
		*team = reply.GetInt64("team", -1);
	}
	return s;
}
status_t launch(const char* type, const With& with, team_id* team)
{
	BMessage m(kLaunch);
	const status_t s = name(m, "type", type);
	return s == B_OK ? launch(m, with, team) : s;
}
status_t launch(const entry_ref* ref, const With& with, team_id* team)
{
	BMessage m(kLaunch);
	const status_t s = name(m, ref);
	return s == B_OK ? launch(m, with, team) : s;
}

enum : int32 { kDocument = 0, kFolder = 1, kProgram = 2 }; // ADD_RECENT's `kind`

void recent(BMessage* refs, int32 kind, int32 max, const char* const* types, int32 count,
            const char* signature)
{
	if (refs == nullptr) {
		return;
	}
	refs->MakeEmpty();
	BMessage m(kGetRecent), reply;
	(void)m.AddInt32("kind", kind);
	(void)m.AddInt32("max", max);
	for (int32 i = 0; types != nullptr && i < count; i++) {
		(void)name(m, "type", types[i]);
	}
	if (signature != nullptr) {
		(void)m.AddString("signature", signature);
	}
	if (max <= 0 || registrar_link().ask(m, reply) != B_OK) {
		return;
	}
	entry_ref ref;
	for (int32 i = 0; reply.FindRef("ref", i, &ref) == B_OK; i++) {
		(void)refs->AddRef("refs", &ref);
	}
}
void add_recent(const entry_ref* ref, int32 kind, const char* signature)
{
	BMessage m(kAddRecent);
	(void)m.AddInt32("kind", kind);
	if (signature == nullptr && be_app != nullptr) {
		signature = be_app->Signature();
	}
	if (signature != nullptr) {
		(void)m.AddString("signature", signature);
	}
	if (name(m, ref) == B_OK) {
		(void)registrar_link().ask(m);
	}
}

} // namespace

constinit const BRoster* const be_roster = &kRoster;

bool BRoster::IsRunning(const char* signature) const
{
	return TeamFor(signature) >= 0;
}
bool BRoster::IsRunning(const entry_ref* ref) const
{
	return TeamFor(ref) >= 0;
}
team_id BRoster::TeamFor(const char* signature) const
{
	app_info info;
	const status_t s = GetAppInfo(signature, &info);
	return s == B_OK ? info.team : s;
}
team_id BRoster::TeamFor(const entry_ref* ref) const
{
	app_info info;
	const status_t s = GetAppInfo(ref, &info);
	return s == B_OK ? info.team : s;
}
void BRoster::GetAppList(BList* teams) const
{
	GetAppList(nullptr, teams);
}
void BRoster::GetAppList(const char* signature, BList* teams) const
{
	if (teams == nullptr) {
		return;
	}
	teams->MakeEmpty();
	BMessage m(kGetList), reply;
	if (signature != nullptr) {
		(void)m.AddString("signature", signature);
	}
	if (registrar_link().ask(m, reply) != B_OK) {
		return;
	}
	int64 team = 0;
	for (int32 i = 0; reply.FindInt64("team", i, &team) == B_OK; i++) {
		(void)teams->AddItem(reinterpret_cast<void*>(team)); // NOLINT(performance-no-int-to-ptr)
	}
}

status_t BRoster::GetAppInfo(const char* signature, app_info* info) const
{
	BMessage m(kGetInfo);
	const status_t s = name(m, "signature", signature);
	return s == B_OK ? info_by(m, info) : s;
}
status_t BRoster::GetAppInfo(const entry_ref* ref, app_info* info) const
{
	BMessage m(kGetInfo);
	const status_t s = name(m, ref);
	return s == B_OK ? info_by(m, info) : s;
}
status_t BRoster::GetRunningAppInfo(team_id team, app_info* info) const
{
	BMessage m(kGetInfo);
	(void)m.AddInt64("team", team);
	return info_by(m, info);
}
status_t BRoster::GetActiveAppInfo(app_info* info) const
{
	BMessage m(kGetInfo);
	(void)m.AddBool("active", true);
	return info_by(m, info);
}

namespace {

status_t find_app(const BMessage& ask, entry_ref* app)
{
	BMessage reply;
	if (app == nullptr) {
		return B_BAD_VALUE;
	}
	const status_t s = registrar_link().ask(ask, reply);
	return s == B_OK ? reply.FindRef("ref", app) : s;
}

} // namespace

status_t BRoster::FindApp(const char* type, entry_ref* app) const
{
	BMessage m(kMimeFindApp);
	const status_t s = name(m, "type", type);
	return s == B_OK ? find_app(m, app) : s;
}
status_t BRoster::FindApp(const entry_ref* file, entry_ref* app) const
{
	BMessage m(kMimeFindApp);
	const status_t s = name(m, file);
	return s == B_OK ? find_app(m, app) : s;
}

status_t BRoster::Broadcast(BMessage* message) const
{
	return Broadcast(message, be_app_messenger);
}
status_t BRoster::Broadcast(BMessage* message, const BMessenger& reply_to) const
{
	if (message == nullptr) {
		return B_BAD_VALUE;
	}
	BMessage m(kBroadcast), reply;
	status_t s = m.AddMessage("message", message);
	if (s == B_OK && reply_to.IsValid()) {
		s = m.AddMessenger("reply_to", reply_to);
	}
	return s == B_OK ? registrar_link().ask(m, reply, Link::Mode::once) : s;
}

status_t BRoster::StartWatching(const BMessenger& target, uint32 events) const
{
	BMessage m(kStartWatching);
	(void)m.AddUInt32("events", events);
	const status_t s = m.AddMessenger("target", target);
	return s == B_OK ? registrar_link().watch(m) : s;
}
status_t BRoster::StopWatching(const BMessenger& target) const
{
	BMessage m(kStopWatching);
	const status_t s = m.AddMessenger("target", target);
	return s == B_OK ? registrar_link().unwatch(m, kStartWatching) : s;
}
status_t BRoster::ActivateApp(team_id team) const
{
	BMessage m(kActivate);
	(void)m.AddInt64("team", team);
	return registrar_link().ask(m);
}

status_t BRoster::Launch(const char* type, BMessage* message, team_id* team) const
{
	return launch(type, {.message = message}, team);
}
status_t BRoster::Launch(const char* type, const BList* messages, team_id* team) const
{
	return launch(type, {.messages = messages}, team);
}
status_t BRoster::Launch(const char* type, int argc, const char* const* args, team_id* team) const
{
	return launch(type, {.argc = argc, .argv = args}, team);
}
status_t BRoster::Launch(const entry_ref* ref, const BMessage* message, team_id* team) const
{
	return launch(ref, {.message = message}, team);
}
status_t BRoster::Launch(const entry_ref* ref, const BList* messages, team_id* team) const
{
	return launch(ref, {.messages = messages}, team);
}
status_t BRoster::Launch(const entry_ref* ref, int argc, const char* const* args,
                         team_id* team) const
{
	return launch(ref, {.argc = argc, .argv = args}, team);
}

void BRoster::GetRecentDocuments(BMessage* refs, int32 max, const char* type,
                                 const char* signature) const
{
	recent(refs, kDocument, max, &type, type == nullptr ? 0 : 1, signature);
}
void BRoster::GetRecentDocuments(BMessage* refs, int32 max, const char* types[], int32 type_count,
                                 const char* signature) const
{
	recent(refs, kDocument, max, types, type_count, signature);
}
void BRoster::GetRecentFolders(BMessage* refs, int32 max, const char* signature) const
{
	recent(refs, kFolder, max, nullptr, 0, signature);
}
void BRoster::GetRecentApps(BMessage* refs, int32 max) const
{
	recent(refs, kProgram, max, nullptr, 0, nullptr);
}
void BRoster::AddToRecentDocuments(const entry_ref* document, const char* signature) const
{
	add_recent(document, kDocument, signature);
}
void BRoster::AddToRecentFolders(const entry_ref* folder, const char* signature) const
{
	add_recent(folder, kFolder, signature);
}

// ---- BMessenger ---------------------------------------------------------------------------------

BMessenger::BMessenger(const char* signature, team_id team, status_t* result)
{
	BMessage m(kGetMessenger), reply;
	status_t s = signature == nullptr && team < 0 ? B_BAD_VALUE : B_OK;
	if (s == B_OK && team < 0) {
		s = m.AddString("signature", signature);
	} else if (s == B_OK) {
		s = m.AddInt64("team", team);
	}
	app_info info;
	if (s == B_OK && team >= 0 && signature != nullptr) { // both are to be the same program
		s = be_roster->GetRunningAppInfo(team, &info);
		if (s == B_OK && strcasecmp(info.signature, signature) != 0) {
			s = B_MISMATCHED_VALUES;
		}
	}
	if (s == B_OK) {
		s = registrar_link().ask(m, reply);
	}
	if (s == B_OK) {
		s = reply.FindMessenger("messenger", this);
	}
	if (result != nullptr) {
		*result = s;
	}
}
