// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A service that has the registrar start programs (LLD-03.4 §8), and asks them (app.hpp) what they
// got. The scenarios are its arguments; launch_test.cpp has the files.
#include "../../../system/kits/app/message/caps.hpp"
#include "../../../system/kits/app/transport/kernel.hpp"
#include "../../../system/kits/storage/private/storage.hpp"
#include "../../../system/servers/registrar/files.hpp"
#include "../../../system/servers/registrar/requests.hpp"
#include "../../../system/servers/registrar/server.hpp"
#include "app.hpp"
#include "kernel_kit.hpp"

#include <AppDefs.h>
#include <AppFileInfo.h>
#include <Clipboard.h>
#include <Entry.h>
#include <List.h>
#include <Looper.h>
#include <Mime.h>
#include <Resources.h>
#include <Roster.h>
#include <algorithm>
#include <cstring>
#include <kaos/abi/ipc.h>
#include <kaos/abi/structs.h>
#include <kaos/fs/namespace.hpp>
#include <kaos/lookup/lookup.hpp>
#include <kaos/messenger.h>
#include <kaos/service/service.hpp>
#include <string>
#include <vector>

namespace kaos::registrar {
Caller me()
{
	return {.words = BPrivate::message_words(), .support = service::self().support};
}
} // namespace kaos::registrar

namespace {

using namespace kaos;
using namespace kaos::registrar;

[[noreturn]] void wrong(const char* what, int line, int64 value)
{
	write_log(
	    ("launcher: FAIL line " + std::to_string(line) + ": " + what + ", " + std::to_string(value))
	        .c_str());
	end_team(3);
}
#define NEED(ok, value)                                                                            \
	do {                                                                                           \
		if (!(ok)) {                                                                               \
			wrong(#ok, __LINE__, int64(value));                                                    \
		}                                                                                          \
	} while (false)

constexpr const char* kSingleApp = "application/x-vnd.test-single";
constexpr const char* kManyApp = "application/x-vnd.test-many";
constexpr const char* kExclusiveApp = "application/x-vnd.test-exclusive";
constexpr const char* kToolApp = "application/x-vnd.test-tool";
constexpr const char* kHomeApp = "application/x-vnd.test-home";

Files& g_files = *new Files; // NOLINT(bugprone-throwing-static-initialization): then the test fails

BMessenger found_desk(uint32_t patience)
{
	kaos_handle_t badge = 0;
	const uint32_t tag =
	    registrar::messenger(me(), service::self().startup.slot(KAOS_SLOT_LOOKUP), patience, badge);
	NEED(tag == 0, tag);
	return BPrivate::messenger_over(badge);
}
BMessenger& desk()
{
	static BMessenger to = found_desk(10'000);
	return to;
}
// The registrar ends, and another one comes.
void renew()
{
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().startup.slot(KAOS_SLOT_LOOKUP),
	                         0x600D'B1E5, kaos_meta(0, 0), 0, 0);
	desk() = found_desk(60'000);
}
status_t request(BMessage& message, BMessage& reply)
{
	reply.MakeEmpty();
	const status_t s = desk().SendMessage(&message, &reply);
	NEED(s == B_OK, s);
	return reply.GetInt32("error", 1);
}
BMessage launch_of(const char* type)
{
	BMessage m(kLaunch);
	(void)m.AddString("type", type);
	return m;
}
int64 started(BMessage m)
{
	BMessage reply;
	const status_t s = request(m, reply);
	NEED(s == B_OK, s);
	const int64 team = reply.GetInt64("team", -1);
	NEED(team > 0 && !reply.GetBool("running", true), team);
	return team;
}
BMessenger app(int64 team) // when it has registered
{
	for (uint32 i = 0; i < 1500; i++) {
		BMessage m(kGetMessenger), reply;
		(void)m.AddInt64("team", team);
		BMessenger to;
		if (request(m, reply) == B_OK && reply.FindMessenger("messenger", &to) == B_OK) {
			return to;
		}
		(void)snooze(10'000);
	}
	wrong("an application has not registered", __LINE__, team);
}
status_t tell(const BMessenger& to, BMessage m, BMessage* back = nullptr)
{
	BMessage reply;
	const status_t s = to.SendMessage(&m, &reply);
	NEED(s == B_OK, s);
	const status_t answer = reply.GetInt32("status", 1);
	if (back != nullptr) {
		*back = std::move(reply);
	}
	return answer;
}
status_t opens(const BMessenger& to, const char* path, uint32 rights = KAOS_FS_READ)
{
	BMessage m(kAppOpen);
	(void)m.AddString("path", path);
	(void)m.AddUInt32("rights", rights);
	return tell(to, m);
}
status_t makes(const BMessenger& to, const char* path)
{
	BMessage m(kAppMake);
	(void)m.AddString("path", path);
	return tell(to, m);
}
std::vector<std::string> strings(const BMessage& m, const char* name)
{
	std::vector<std::string> all;
	const char* text = nullptr;
	for (int32 i = 0; m.FindString(name, i, &text) == B_OK; i++) {
		all.emplace_back(text);
	}
	return all;
}
int32 ready_after(const BMessenger& to) // how much had come before its ReadyToRun()
{
	BMessage m(kAppGot), reply;
	return to.SendMessage(&m, &reply) == B_OK ? reply.GetInt32("ready", -2) : -3;
}
std::vector<std::string> got(const BMessenger& to, const char* what = "got")
{
	BMessage reply;
	NEED(tell(to, BMessage(kAppGot), &reply) == B_OK, 0);
	return strings(reply, what);
}

class Ears : public BLooper
{
  public:
	Ears() : BLooper("ears") {}
	void MessageReceived(BMessage* m) override
	{
		if (m->what == kSomeAppLaunched) {
			(void)__atomic_fetch_add(&launched, 1, __ATOMIC_RELEASE);
		} else if (m->what == kSomeAppQuit) {
			const int64 team = m->GetInt64("team", -1);
			if (const uint32 n = __atomic_load_n(&ends, __ATOMIC_RELAXED); n < 8) {
				order[n] = team;
				when[n] = system_time();
				__atomic_store_n(&ends, n + 1, __ATOMIC_RELEASE);
			}
			__atomic_store_n(&quit, team, __ATOMIC_RELEASE);
		}
	}
	uint32 launched = 0;
	int64 quit = 0;
	uint32 ends = 0; // how many of these are there
	int64 order[8]{};
	bigtime_t when[8]{};
};
Ears& ears()
{
	static Ears* const e = [] {
		auto* const made = new Ears;
		NEED(made->Run() >= 0, 0);
		BMessage watch(kStartWatching), reply;
		(void)watch.AddMessenger("target", BMessenger(made));
		(void)watch.AddUInt32("events", kWatchLaunched | kWatchQuit);
		NEED(request(watch, reply) == B_OK, 0);
		return made;
	}();
	return *e;
}
void end(int64 team, const BMessenger& to)
{
	Ears& e = ears();
	BMessage m(kAppEnd), reply;
	(void)to.SendMessage(&m, &reply);
	for (uint32 i = 0; __atomic_load_n(&e.quit, __ATOMIC_ACQUIRE) != team; i++) {
		NEED(i < 1500, e.quit);
		(void)snooze(10'000);
	}
	BMessage info(kGetInfo);
	(void)info.AddInt64("team", team);
	NEED(request(info, reply) == B_BAD_TEAM_ID, 0);
}
entry_ref ref_to(const char* path, uint32_t rights)
{
	OpenFile f, above;
	const std::string whole(path);
	NEED(g_files.open(path, rights | KAOS_FS_EXPORT, f) == B_OK, 0);
	NEED(g_files.open(whole.substr(0, whole.rfind('/')), 0, above) == B_OK, 0);
	Exported e;
	NEED(g_files.give(f, rights | KAOS_FS_EXPORT, e) == B_OK, 0);
	entry_ref ref(dev_t(e.volume), ino_t(above.info.ino),
	              whole.substr(whole.rfind('/') + 1).c_str());
	ref.cap = new BPrivate::SharedHandle(e.badge);
	return ref;
}

// One from its start to its end, and what the roster says meanwhile.
void one()
{
	(void)ears();
	const int64 team = started(launch_of(kSingleApp));
	const BMessenger to = app(team);
	BMessage info(kGetInfo), reply, about;
	(void)info.AddString("signature", kSingleApp);
	NEED(request(info, reply) == B_OK && reply.FindMessage("info", &about) == B_OK, 0);
	NEED(about.GetInt64("team", 0) == team, about.GetInt64("team", 0));
	entry_ref ref;
	NEED(about.FindRef("ref", &ref) == B_OK && ref.cap == nullptr && std::string(ref.name) == "app",
	     0);
	NEED(got(to, "argv") == std::vector<std::string>{"/apps/single/app"}, 0);
	const std::vector<std::string> before = g_files.directories("/tmp");
	NEED(before.size() == 1, before.size());

	// Again: the same one gets what this launch had for it.
	BMessage again = launch_of(kSingleApp);
	(void)again.AddString("argv", "-x");
	(void)again.AddString("argv", "file");
	BMessage note(kAppNote);
	(void)note.AddInt32("n", 7);
	(void)again.AddMessage("message", &note);
	status_t s = request(again, reply);
	NEED(s == B_ALREADY_RUNNING, s);
	NEED(reply.GetInt64("team", 0) == team && reply.GetBool("running", false), 0);
	// By a document that only its type leads from, and by the program's own file.
	const entry_ref note_ref = ref_to("/home/Documents/letter", KAOS_FS_READ | KAOS_FS_READ_ATTR);
	BMessage document(kLaunch);
	(void)document.AddRef("ref", &note_ref);
	s = request(document, reply);
	NEED(s == B_ALREADY_RUNNING && reply.GetInt64("team", 0) == team, s);
	const entry_ref file = ref_to("/apps/single/app", kRunFile | KAOS_FS_READ_ATTR);
	BMessage by_file(kLaunch);
	(void)by_file.AddRef("ref", &file);
	s = request(by_file, reply);
	NEED(s == B_ALREADY_RUNNING, s);
	std::vector<std::string> all;
	for (uint32 i = 0; i < 500 && all.size() < 3; i++) {
		(void)snooze(10'000);
		all = got(to);
	}
	for (const std::string& each : all) {
		write_log(("it got: " + each).c_str());
	}
	NEED((all == std::vector<std::string>{"argv -x file", "note 7", "refs letter open"}),
	     all.size());

	end(team, to);
	for (uint32 i = 0; !g_files.directories("/tmp").empty(); i++) {
		NEED(i < 500, 0); // its own directory went with it
		(void)snooze(10'000);
	}
	NEED(ears().launched == 1, ears().launched);

	s = request(document = launch_of("application/x-vnd.test-nobody"), reply);
	NEED(s == B_LAUNCH_FAILED_APP_NOT_FOUND && reply.GetInt64("team", 0) == -1, s);
	s = request(document = launch_of("image/x-unheard"), reply);
	NEED(s == B_LAUNCH_FAILED_NO_PREFERRED_APP, s);
	s = request(document = launch_of("application/x-vnd.test-liar"), reply); // inside it is another
	NEED(s == B_LAUNCH_FAILED_APP_NOT_FOUND, s);
	BMessage text(kLaunch);
	const entry_ref broken = ref_to("/apps/broken", kRunFile | KAOS_FS_READ_ATTR);
	(void)text.AddRef("ref", &broken);
	s = request(text, reply);
	NEED(s == B_LAUNCH_FAILED_EXECUTABLE, s);
}

// What came before it registered arrives in its order, once.
void queue()
{
	BMessage m = launch_of(kManyApp);
	(void)m.AddString("argv", "first");
	for (int32 i = 0; i < 20; i++) {
		BMessage note(kAppNote);
		(void)note.AddInt32("n", i);
		(void)m.AddMessage("message", &note);
	}
	const int64 team = started(m), other = started(launch_of(kManyApp));
	NEED(team != other, team);
	const BMessenger to = app(team), second = app(other);
	std::vector<std::string> all;
	for (uint32 i = 0; i < 500 && all.size() < 21; i++) {
		(void)snooze(10'000);
		all = got(to);
	}
	NEED(all.size() == 21 && all[0] == "argv first", all.size());
	for (size_t i = 1; i < all.size(); i++) {
		NEED(all[i] == "note " + std::to_string(i - 1), i);
	}
	NEED(ready_after(to) == 21, ready_after(to));
	NEED(got(to, "argv").size() == 2, 0);
	NEED(got(second).empty() && got(second, "argv").size() == 1, 0);
	end(team, to);
	end(other, second);
}

struct Pair {
	const char* type;
	int64 team;
	status_t status;
};
int32 launches(void* pair)
{
	auto* const p = static_cast<Pair*>(pair);
	BMessage m = launch_of(p->type), reply;
	p->status = request(m, reply);
	p->team = reply.GetInt64("team", -1);
	return 0;
}
// Two launches at the same moment are one program.
void single()
{
	for (uint32 turn = 0; turn < 12; turn++) {
		Pair pairs[2]{};
		thread_id t[2];
		for (uint32 i = 0; i < 2; i++) {
			pairs[i].type = turn % 2 == 0 ? kSingleApp : kExclusiveApp;
			t[i] = spawn_thread(launches, "launches", B_NORMAL_PRIORITY, &pairs[i]);
			NEED(resume_thread(t[i]) == B_OK, t[i]);
		}
		for (const thread_id each : t) {
			status_t over = 0;
			(void)wait_for_thread(each, &over);
		}
		NEED(pairs[0].status == B_OK || pairs[0].status == B_ALREADY_RUNNING, pairs[0].status);
		NEED(pairs[1].status == B_OK || pairs[1].status == B_ALREADY_RUNNING, pairs[1].status);
		NEED(pairs[0].team == pairs[1].team && pairs[0].team > 0, pairs[1].team);
		end(pairs[0].team, app(pairs[0].team));
	}
}

// Every line of §4.5, and what lies beside it.
void name_space()
{
	const int64 team = started(launch_of(kSingleApp));
	const BMessenger to = app(team);
	constexpr uint32 kWrite = KAOS_FS_WRITE, kExecute = KAOS_FS_EXECUTE;
	const auto refused = [&](const char* path, uint32 rights = KAOS_FS_READ) {
		const status_t s = opens(to, path, rights);
		if (s == B_OK) {
			write_log(path);
		}
		NEED(s != B_OK, rights);
	};
	const auto opened = [&](const char* path, uint32 rights = KAOS_FS_READ) {
		const status_t s = opens(to, path, rights);
		if (s != B_OK) {
			write_log(path);
		}
		NEED(s == B_OK, s);
	};
	opened("/system/marker", KAOS_FS_READ | kExecute);
	refused("/system/marker", kWrite);
	NEED(makes(to, "/system/mine") != B_OK, 0);
	opened("/apps/single/app", KAOS_FS_READ | kExecute);
	refused("/apps/single/app", kWrite);
	refused("/apps/single/../tool/app");
	refused("/apps/tool/app");
	refused("/home/config/settings/kaos_policy");
	refused("/home/config/settings");
	refused("/home/config/settings/test-single/../kaos_policy");
	refused("/home/config/settings/x-vnd.test-single/../kaos_policy");
	refused("/home/Documents/letter"); // it asked for it, and nobody could be asked
	refused("/home/secret");
	refused("/var/lib/registrar/roster");
	refused("/var/log");
	refused("/dev");
	NEED(makes(to, "/home/config/settings/x-vnd.test-single/state") == B_OK, 0);
	NEED(makes(to, "/home/config/cache/x-vnd.test-single/state") == B_OK, 0);
	refused("/home/config/cache/x-vnd.test-single/state", kExecute);
	NEED(makes(to, "/tmp/mine") == B_OK, 0);
	refused("/tmp/mine", kExecute);
	NEED(!g_files.has_name("/tmp/mine"), 0); // it has one of its own
	BMessage slot(kAppSlot);
	(void)slot.AddString("name", "domain-factory");
	NEED(tell(to, slot) == B_NAME_NOT_FOUND, 0);

	// A tool of the system's gets what it asks for: it is the user.
	const int64 tool = started(launch_of(kToolApp));
	const BMessenger with = app(tool);
	NEED(opens(with, "/home/secret", KAOS_FS_READ | kWrite) == B_OK, 0);
	NEED(opens(with, "/apps/single/app", kWrite) == B_OK, 0);
	NEED(opens(with, "/system/marker", kWrite) != B_OK, 0);
	NEED(makes(with, "/tmp/shared") == B_OK && g_files.has_name("/tmp/shared"), 0);
	NEED(tell(with, slot) == B_OK, 0);
	end(tool, with);
	end(team, to);
}

status_t asks(const BMessenger& to, const char* field, const char* value, int64* team = nullptr,
              const char* argv = nullptr)
{
	BMessage m(kAppLaunch), reply;
	(void)m.AddString(field, value);
	if (argv != nullptr) {
		(void)m.AddString("argv", argv);
	}
	const status_t s = tell(to, m, &reply);
	NEED(s == B_OK, s);
	if (team != nullptr) {
		*team = reply.GetInt64("team", -1);
	}
	return reply.GetInt32("answer", 1);
}
// §4.4 step 2, LLD-03.5 §4.6: a confined program starts others, but nothing that it wrote, and it
// has no words for them.
void own_exe()
{
	const int64 team = started(launch_of(kSingleApp));
	const BMessenger to = app(team);
	constexpr const char* kCopy = "/home/config/cache/x-vnd.test-single/app";
	std::string program;
	NEED(g_files.read("/home/bin/app", size_t{1} << 20, program) == B_OK, 0);
	NEED(g_files.replace(kCopy, program, false) == B_OK, 0);
	status_t s = asks(to, "path", kCopy);
	NEED(s == B_PERMISSION_DENIED, s);
	s = asks(to, "type", kHomeApp); // which is in /home/bin, where anybody may write
	NEED(s == B_LAUNCH_FAILED_APP_NOT_FOUND, s);
	int64 other = 0;
	s = asks(to, "type", kManyApp, &other, "--with-words");
	NEED(s == B_PERMISSION_DENIED, s);
	s = asks(to, "type", kManyApp, &other);
	NEED(s == B_OK && other > 0, s);
	BMessage m(kGetMessenger), reply; // the service may have any
	end(other, app(other));
	end(team, to);
	const int64 home = started(launch_of(kHomeApp)); // the service itself may start it
	end(home, app(home));
}

// The registrar ends with programs running, and another one comes (§4.10).
void restart()
{
	(void)ears();
	const int64 team = started(launch_of(kSingleApp));
	const BMessenger to = app(team);
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().startup.slot(KAOS_SLOT_LOOKUP),
	                         0x600D'B1E5, kaos_meta(0, 0), 0, 0);
	kaos_handle_t badge = 0;
	const uint32_t tag =
	    registrar::messenger(me(), service::self().startup.slot(KAOS_SLOT_LOOKUP), 60'000, badge);
	NEED(tag == 0, tag);
	const BMessenger next = BPrivate::messenger_over(badge);
	BMessage info(kGetInfo), reply, about;
	(void)info.AddInt64("team", team);
	NEED(next.SendMessage(&info, &reply) == B_OK && reply.GetInt32("error", 1) == B_OK, 0);
	NEED(reply.FindMessage("info", &about) == B_OK &&
	         std::string(about.GetString("signature", "")) == kSingleApp,
	     0);
	// It is known as the one of its kind, and it is seen to end.
	BMessage again = launch_of(kSingleApp);
	NEED(next.SendMessage(&again, &reply) == B_OK, 0);
	NEED(reply.GetInt32("error", 1) == B_ALREADY_RUNNING && reply.GetInt64("team", 0) == team,
	     reply.GetInt32("error", 1));
	BMessage over(kAppEnd);
	(void)to.SendMessage(&over, &reply);
	for (uint32 i = 0;; i++) {
		NEED(i < 1500, 0);
		NEED(next.SendMessage(&info, &reply) == B_OK, 0);
		if (reply.GetInt32("error", 1) == B_BAD_TEAM_ID) {
			break;
		}
		(void)snooze(10'000);
	}
	NEED(next.SendMessage(&again, &reply) == B_OK && reply.GetInt32("error", 1) == B_OK, 0);
	desk() = next;
	(void)app(reply.GetInt64("team", 0)); // a team half started does not outlive the test well
}

// ---- The MIME database (§3.4, §4.8) ----

class TypeEars : public BLooper
{
  public:
	TypeEars() : BLooper("type ears") {}
	void MessageReceived(BMessage* m) override
	{
		if (m->what == 'MMCH') {
			const std::string type(m->GetString("be:type", ""));
			if (type == "text/x-letter") {
				(void)__atomic_fetch_or(&letter, m->GetInt32("be:which", 0), __ATOMIC_RELEASE);
			}
		}
	}
	int32 letter = 0;
};
BMessage set_of(const char* type, const char* which, type_code is, const std::string& data)
{
	BMessage m(kMimeSet);
	(void)m.AddString("type", type);
	(void)m.AddString("which", which);
	(void)m.AddData("data", is, data.data(), ssize_t(data.size()), false);
	return m;
}
std::string text_of(const char* path, const char* attribute)
{
	OpenFile f;
	std::string value;
	if (g_files.open(path, uint32_t{KAOS_FS_READ_ATTR}, f) != B_OK ||
	    g_files.attribute(f, attribute, 1024, value) != B_OK) {
		return "none";
	}
	return value.c_str();
}
status_t asks(const BMessenger& to, const BMessage& what, const char* path = nullptr,
              uint32 rights = 0, BMessage* back = nullptr)
{
	BMessage m(kAppAsk), reply;
	(void)m.AddMessage("ask", &what);
	if (path != nullptr) {
		(void)m.AddString("path", path);
		(void)m.AddUInt32("rights", rights);
	}
	const status_t s = tell(to, m, &reply);
	NEED(s == B_OK, s);
	if (back != nullptr) {
		*back = reply;
	}
	return reply.GetInt32("answer", 1);
}
std::string finds(const BMessenger& to, const char* type)
{
	BMessage m(kMimeFindApp), reply;
	(void)m.AddString("type", type);
	const status_t s = to.SendMessage(&m, &reply);
	NEED(s == B_OK, s);
	entry_ref ref;
	const bool there = reply.GetInt32("error", 1) == B_OK;
	NEED(!there || (reply.FindRef("ref", &ref) == B_OK && ref.cap == nullptr &&
	                std::string(ref.name) == "app"),
	     0);
	return there ? reply.GetString("signature", "") : "none";
}
void types()
{
	auto* const listens = new TypeEars;
	NEED(listens->Run() >= 0, 0);
	BMessage watch(kMimeStartWatching), reply;
	(void)watch.AddMessenger("target", BMessenger(listens));
	status_t s = request(watch, reply);
	NEED(s == B_OK, s);

	// A service writes the user's layer, and who watches is told.
	const std::string z(1, '\0');
	constexpr const char* kLetter = "/home/config/settings/mime_db/text/x-letter";
	BMessage m = set_of("Text/X-Letter", "META:PREF_APP", 'MSIG', kHomeApp + z);
	NEED(finds(desk(), "text/x-letter") == kSingleApp, 0); // its supertype's
	s = request(m, reply);
	NEED(s == B_OK, s);
	NEED(text_of(kLetter, "META:PREF_APP") == kHomeApp, 0);
	NEED(finds(desk(), "text/x-letter") == kHomeApp, 0);
	for (uint32 i = 0; __atomic_load_n(&listens->letter, __ATOMIC_ACQUIRE) != 2; i++) {
		NEED(i < 500, listens->letter);
		(void)snooze(10'000);
	}
	m = BMessage(kMimeUnset);
	(void)m.AddString("type", "text/x-letter");
	(void)m.AddString("which", "META:PREF_APP");
	s = request(m, reply);
	NEED(s == B_OK && finds(desk(), "text/x-letter") == kSingleApp, s);
	s = request(m = set_of("../../etc", "META:PREF_APP", 'MSIG', kHomeApp + z), reply);
	NEED(s == B_BAD_VALUE, s);

	// What files are: by their bytes, by their names, and a whole tree.
	s = request(m = set_of("image/gif", "META:SNIFF_RULE", B_STRING_TYPE, "0.8 ('GIF8')" + z),
	            reply);
	NEED(s == B_OK, s);
	const uint32 rights = uint32{KAOS_FS_READ} | KAOS_FS_READ_ATTR | KAOS_FS_WRITE_ATTR;
	for (const auto& [name, data] : {std::pair("/home/Documents/in/picture", "GIF89a..."),
	                                 std::pair("/home/Documents/in/below/words", "only words"),
	                                 std::pair("/home/Documents/in/below/noise", "\x01\x02\xff"),
	                                 std::pair("/home/Documents/in/typed", "GIF89a...")}) {
		s = g_files.replace(name, data, false);
		NEED(s == B_OK, s);
	}
	{
		OpenFile f;
		NEED(g_files.open("/home/Documents/in/typed", rights, f) == B_OK, 0);
		s = g_files.set_attribute(f, "BEOS:TYPE", 'MIMS', "text/x-letter" + z);
		NEED(s == B_OK, s);
	}
	const entry_ref tree = ref_to("/home/Documents/in", rights);
	m = BMessage(kMimeUpdate);
	(void)m.AddRef("ref", &tree);
	(void)m.AddBool("recursive", true);
	s = request(m, reply);
	NEED(s == B_OK, s);
	const auto is = [](const char* path) { return text_of(path, "BEOS:TYPE"); };
	NEED(is("/home/Documents/in") == "application/x-vnd.be-directory", 0);
	NEED(is("/home/Documents/in/picture") == "image/gif", 0);
	NEED(is("/home/Documents/in/below/words") == "text/plain", 0);
	NEED(is("/home/Documents/in/below/noise") == "application/octet-stream", 0);
	NEED(is("/home/Documents/in/typed") == "text/x-letter", 0); // it had one
	(void)m.AddInt32("force", 2);
	s = request(m, reply);
	NEED(s == B_OK && is("/home/Documents/in/typed") == "image/gif", s);

	// A document without a type is opened by what it is.
	NEED(g_files.replace("/home/Documents/untyped", "only words", false) == B_OK, 0);
	const entry_ref untyped =
	    ref_to("/home/Documents/untyped", uint32_t{KAOS_FS_READ} | KAOS_FS_READ_ATTR);
	BMessage open(kLaunch);
	(void)open.AddRef("ref", &untyped);
	const int64 team = started(open);
	const BMessenger to = app(team);
	NEED(is("/home/Documents/untyped") == "none", 0); // to open a file does not change it

	// A confined program claims what its executable says it opens, and nothing else.
	const BMessage own = set_of("text/x-own", "META:PREF_APP", 'MSIG', kSingleApp + z);
	s = asks(to, own);
	NEED(s == B_OK && finds(desk(), "text/x-own") == kSingleApp, s);
	NEED(text_of("/var/lib/registrar/mime_claims/text/x-own", "META:PREF_APP") == kSingleApp, 0);
	NEED(!g_files.has_name("/home/config/settings/mime_db/text/x-own"), 0);
	s = asks(to, set_of("image/gif", "META:PREF_APP", 'MSIG', kSingleApp + z));
	NEED(s == B_NOT_ALLOWED, s);
	m = BMessage(kMimeDelete);
	(void)m.AddString("type", "image/gif");
	s = asks(to, m);
	NEED(s == B_NOT_ALLOWED, s);
	// It has the registrar write only where it could itself.
	constexpr const char* kMine = "/home/config/cache/x-vnd.test-single/mine";
	NEED(makes(to, kMine) == B_OK, 0);
	const BMessage update(kMimeUpdate);
	s = asks(to, update, kMine, uint32{KAOS_FS_READ} | KAOS_FS_READ_ATTR);
	NEED(s != B_OK && is(kMine) == "none", s);
	s = asks(to, update, kMine, rights);
	NEED(s == B_OK && is(kMine) == "application/octet-stream", s);

	// Another registrar knows whose the claim is; the user's word is above it.
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().startup.slot(KAOS_SLOT_LOOKUP),
	                         0x600D'B1E5, kaos_meta(0, 0), 0, 0);
	kaos_handle_t badge = 0;
	const uint32_t tag =
	    registrar::messenger(me(), service::self().startup.slot(KAOS_SLOT_LOOKUP), 60'000, badge);
	NEED(tag == 0, tag);
	const BMessenger next = BPrivate::messenger_over(badge);
	NEED(finds(next, "text/x-own") == kSingleApp, 0);
	m = set_of("text/x-own", "META:PREF_APP", 'MSIG', kHomeApp + z);
	NEED(next.SendMessage(&m, &reply) == B_OK && reply.GetInt32("error", 1) == B_OK, 0);
	NEED(finds(next, "text/x-own") == kHomeApp, 0);
}

// ---- Recent documents (§4.8), and the policy (LLD-03.5 §3.4) ----

BMessage recent_of(int32 kind, int32 max = 100)
{
	BMessage m(kGetRecent);
	(void)m.AddInt32("kind", kind);
	(void)m.AddInt32("max", max);
	return m;
}
BMessage adds(int32 kind, const char* signature)
{
	BMessage m(kAddRecent);
	(void)m.AddInt32("kind", kind);
	(void)m.AddString("signature", signature);
	return m;
}
BMessage policy_of(int32 op, const char* need = nullptr, int32 answer = 0)
{
	BMessage m(kPolicy);
	(void)m.AddInt32("op", op);
	if (op == 1 || op == 2) {
		(void)m.AddString("signature", kSingleApp);
		(void)m.AddString("path", "/apps/single/app");
	}
	if (need != nullptr) {
		(void)m.AddString("need", need);
		(void)m.AddInt32("answer", answer);
	}
	return m;
}
// The same by the classes that programs have for it (LLD-04.3 §4.12), over a restart too.
class Clips : public BLooper
{
  public:
	Clips() : BLooper("clips") {}
	void MessageReceived(BMessage* m) override
	{
		if (m->what == B_CLIPBOARD_CHANGED) {
			(void)__atomic_fetch_add(&changes, 1, __ATOMIC_RELEASE);
		} else if (m->what == B_SOME_APP_QUIT) {
			__atomic_store_n(&quit, m->GetInt64("team", -1), __ATOMIC_RELEASE);
		}
	}
	uint32 changes = 0;
	int64 quit = 0;
};
std::string clip()
{
	NEED(be_clipboard->Lock(), 0);
	std::string text = be_clipboard->Data()->GetString("text", "");
	be_clipboard->Unlock();
	return text;
}
void to_clip(const char* text)
{
	NEED(be_clipboard->Lock(), 0);
	(void)be_clipboard->Clear();
	(void)be_clipboard->Data()->AddString("text", text);
	const status_t s = be_clipboard->Commit();
	be_clipboard->Unlock();
	NEED(s == B_OK, s);
}
template <class F> void soon(int line, F&& f)
{
	for (uint32 i = 0; !f(); i++) {
		if (i == 1500) {
			wrong("it does not come", line, 0);
		}
		(void)snooze(10'000);
	}
}
void kit()
{
	auto* const clips = new Clips;
	NEED(clips->Run() >= 0, 0);
	const BMessenger here(clips);
	NEED(be_roster->StartWatching(here) == B_OK, be_roster->StartWatching(here));
	NEED(be_clipboard->StartWatching(here) == B_OK, 0);

	const char* const args[] = {"-x", "file"};
	team_id team = 0, same = 0;
	status_t s = be_roster->Launch(kSingleApp, 2, args, &team);
	NEED(s == B_OK && team > 0, s);
	soon(__LINE__, [&] { return BMessenger(kSingleApp).IsValid(); });
	const BMessenger to(kSingleApp);
	NEED(got(to) == std::vector<std::string>{"argv -x file"}, 0);
	BMessage note(kAppNote);
	(void)note.AddInt32("n", 3);
	s = be_roster->Launch(kSingleApp, &note, &same);
	NEED(s == B_ALREADY_RUNNING && same == team, s);
	soon(__LINE__, [&] { return got(to).size() == 2; });

	app_info info;
	NEED(be_roster->IsRunning(kSingleApp) && be_roster->TeamFor(kSingleApp) == team, 0);
	s = be_roster->GetRunningAppInfo(team, &info);
	NEED(s == B_OK && info.team == team && std::string(info.signature) == kSingleApp &&
	         std::string(info.ref.name) == "app",
	     s);
	NEED(be_roster->TeamFor(&info.ref) == team, 0);
	BList teams;
	be_roster->GetAppList(kSingleApp, &teams);
	NEED(teams.CountItems() == 1 && int64(teams.ItemAt(0)) == team, teams.CountItems());
	NEED(BMessenger("application/x-vnd.test-nobody", -1, &s).IsValid() == false &&
	         s == B_NAME_NOT_FOUND,
	     s);
	NEED(!BMessenger(kManyApp, team, &s).IsValid() && s == B_MISMATCHED_VALUES, s);
	NEED(!be_roster->IsRunning(kManyApp), 0);

	// A program that is not active sees nothing of the clipboard, but may write to it.
	to_clip("one");
	NEED(be_clipboard->LocalCount() == be_clipboard->SystemCount(), be_clipboard->LocalCount());
	soon(__LINE__, [&] { return __atomic_load_n(&clips->changes, __ATOMIC_ACQUIRE) == 1; });
	BMessage put(kAppClip), back;
	(void)put.AddString("text", "two");
	s = tell(to, put, &back);
	NEED(s == B_OK && std::string(back.GetString("text", "?")).empty(), s);
	NEED(be_clipboard->LocalCount() != be_clipboard->SystemCount(), 0);
	soon(__LINE__, [&] { return __atomic_load_n(&clips->changes, __ATOMIC_ACQUIRE) == 2; });
	NEED(clip() == "two", 0);
	// What another one wrote since is not lost.
	NEED(be_clipboard->Lock(), 0);
	s = tell(to, put, &back);
	NEED(s == B_OK, s);
	NEED(be_clipboard->Commit(true) == B_ERROR, 0);
	NEED(be_clipboard->Revert() == B_OK, 0);
	NEED(be_clipboard->Commit(true) == B_OK, 0);
	be_clipboard->Unlock();

	// The registrar ends. The program registers with the next one by itself, and who watched
	// watches.
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().startup.slot(KAOS_SLOT_LOOKUP),
	                         0x600D'B1E5, kaos_meta(0, 0), 0, 0);
	NEED(clip().empty(), 0); // it went with it, whatever the count is
	soon(__LINE__, [&] { return BMessenger(kSingleApp).IsValid(); });
	NEED(BMessenger(kSingleApp).Team() == to.Team(), 0);
	const uint32 before = __atomic_load_n(&clips->changes, __ATOMIC_ACQUIRE);
	to_clip("three");
	soon(__LINE__, [&] { return __atomic_load_n(&clips->changes, __ATOMIC_ACQUIRE) > before; });
	BMessage over(kAppEnd);
	(void)to.SendMessage(&over, &back);
	soon(__LINE__, [&] { return __atomic_load_n(&clips->quit, __ATOMIC_ACQUIRE) == team; });
	NEED(!be_roster->IsRunning(kSingleApp), 0);
	NEED(be_roster->StopWatching(here) == B_OK, 0);
	NEED(be_clipboard->StopWatching(here) == B_OK, 0);
}

// BMimeType, and what a file says of a program (HLD-06 §5.2).
class TypeWatcher : public BLooper
{
  public:
	TypeWatcher() : BLooper("types") {}
	void MessageReceived(BMessage* m) override
	{
		if (m->what == B_META_MIME_CHANGED &&
		    BMimeType(m->GetString("be:type", "")) == "text/x-kit") {
			(void)__atomic_fetch_or(&which, uint32(m->GetInt32("be:which", 0)), __ATOMIC_RELEASE);
		}
	}
	uint32 which = 0;
};
std::string guessed(const char* path)
{
	entry_ref ref;
	BMimeType type;
	status_t s = BEntry(path).GetRef(&ref);
	NEED(s == B_OK, s);
	s = BMimeType::GuessMimeType(&ref, &type);
	NEED(s == B_OK, s);
	return type.Type();
}
void mime_classes()
{
	auto* const watcher = new TypeWatcher;
	NEED(watcher->Run() >= 0, 0);
	NEED(BMimeType::StartWatching(BMessenger(watcher)) == B_OK, 0);
	BMimeType type("Text/X-Kit"), other;
	char text[B_MIME_TYPE_LENGTH];
	NEED(type.IsValid() && !type.IsSupertypeOnly() && std::string(type.Type()) == "Text/X-Kit", 0);
	NEED(type == "text/x-kit" && type.GetSupertype(&other) == B_OK && other == "text", 0);
	NEED(other.IsSupertypeOnly() && other.Contains(&type) && !type.Contains(&other), 0);
	NEED(!BMimeType::IsValid("../x") && !BMimeType::IsValid("a/b/c") && !BMimeType::IsValid(""), 0);
	NEED(!type.IsInstalled() && type.GetPreferredApp(text) == B_ENTRY_NOT_FOUND, 0);

	NEED(type.Install() == B_OK && type.IsInstalled(), 0);
	status_t s = type.SetPreferredApp(kHomeApp);
	NEED(s == B_OK, s);
	s = type.GetPreferredApp(text);
	NEED(s == B_OK && std::string(text) == kHomeApp, s);
	NEED(type.SetShortDescription("Kit's words") == B_OK, 0);
	NEED(type.GetShortDescription(text) == B_OK && std::string(text) == "Kit's words", 0);
	BMessage extensions, back;
	(void)extensions.AddString("extensions", "kit");
	NEED(type.SetFileExtensions(&extensions) == B_OK, 0);
	NEED(type.GetFileExtensions(&back) == B_OK &&
	         std::string(back.GetString("extensions", "")) == "kit",
	     0);
	BString rule;
	NEED(type.SetSnifferRule("0.9 (\"KIT!\"") == B_BAD_MIME_SNIFFER_RULE, 0);
	NEED(BMimeType::CheckSnifferRule("0.9 (\"KIT!\"", &rule) == B_BAD_MIME_SNIFFER_RULE &&
	         rule.FindFirst("^") > 0,
	     0);
	NEED(type.SetSnifferRule("0.9 (\"KIT!\")") == B_OK, 0);
	NEED(type.GetSnifferRule(&rule) == B_OK && rule == "0.9 (\"KIT!\")", 0);
	soon(__LINE__, [&] {
		return __atomic_load_n(&watcher->which, __ATOMIC_ACQUIRE) ==
		       (uint32{B_MIME_TYPE_CREATED} | B_PREFERRED_APP_CHANGED |
		        B_SHORT_DESCRIPTION_CHANGED | B_FILE_EXTENSIONS_CHANGED | B_SNIFFER_RULE_CHANGED);
	});
	NEED(BMimeType::GetInstalledTypes("text", &back) == B_OK, 0);
	const std::vector<std::string> all = strings(back, "types");
	NEED(std::ranges::find(all, "text/x-kit") != all.end(), all.size());

	// Its files, by their bytes and by their name.
	NEED(g_files.replace("/home/Documents/bytes", "KIT! and more", false) == B_OK, 0);
	NEED(g_files.replace("/home/Documents/name.KIT", "only words", false) == B_OK, 0);
	NEED(guessed("/home/Documents/bytes") == "text/x-kit", 0);
	NEED(guessed("/home/Documents/name.KIT") == "text/x-kit", 0);
	NEED(guessed("/home/Documents") == "application/x-vnd.be-directory", 0);
	NEED(BMimeType::GuessMimeType("a.kit", &other) == B_OK && other == type, 0);
	NEED(BMimeType::GuessMimeType("a.unknown", &other) == B_OK && other == B_FILE_MIME_TYPE, 0);
	NEED(BMimeType::GuessMimeType("KIT!", 4, &other) == B_OK && other == type, 0);
	NEED(update_mime_info("/home/Documents/bytes", 0, 1, 0) == B_OK, 0);
	BNode bytes("/home/Documents/bytes");
	BNodeInfo node(&bytes);
	NEED(node.GetType(text) == B_OK && std::string(text) == "text/x-kit", 0);

	// A program: its own word is in its resources, and nobody changes it.
	BFile file("/apps/single/app", B_READ_ONLY);
	BAppFileInfo info(&file);
	uint32 flags = 77;
	BMessage types;
	s = info.GetSignature(text);
	NEED(s == B_OK && std::string(text) == kSingleApp, s);
	NEED(info.IsUsingResources() && info.GetAppFlags(&flags) == B_OK && flags == B_SINGLE_LAUNCH,
	     flags);
	NEED(info.GetSupportedTypes(&types) == B_OK && info.IsSupportedType("text/x-own"), 0);
	NEED(!info.IsSupportedType("image/gif"), 0);
	version_info version{};
	NEED(info.GetVersionInfo(&version, B_APP_VERSION_KIND) == B_ENTRY_NOT_FOUND, 0);
	s = info.SetSignature(kManyApp);
	NEED(s == B_NOT_ALLOWED, s);
	NEED(info.GetSignature(text) == B_OK && std::string(text) == kSingleApp, 0);
	entry_ref hint;
	s = BMimeType(kSingleApp).GetAppHint(&hint);
	NEED(s == B_OK && std::string(hint.name) == "app", s);

	// A file of resources is anybody's to write, and says the same when it is read again.
	{
		BFile fresh("/home/Documents/mine.rsrc",
		            uint32{B_READ_WRITE} | B_CREATE_FILE | B_ERASE_FILE);
		BResources r(&fresh);
		NEED(r.InitCheck() == B_OK, r.InitCheck());
		NEED(r.AddResource('MINE', 7, "seven", 5, "lucky") == B_OK, 0);
		NEED(r.AddResource('MINE', -2, "", 0) == B_OK, 0);
		NEED(r.AddResource('AAAA', 1, "gone", 4) == B_OK, 0);
		NEED(r.RemoveResource('AAAA', 1) == B_OK && r.Sync() == B_OK, 0);
	}
	BResources r("/home/Documents/mine.rsrc");
	size_t size = 0;
	int32 id = 0;
	const char* name = nullptr;
	const void* const data = r.LoadResource('MINE', "lucky", &size);
	NEED(data != nullptr && size == 5 && std::memcmp(data, "seven", 5) == 0, size);
	NEED(r.GetResourceInfo('MINE', int32{0}, &id, &name, &size) && id == -2 && size == 0, id);
	NEED(r.GetResourceInfo('MINE', 1, &id, &name, &size) && id == 7, id);
	NEED(!r.HasResource('AAAA', 1) && !r.GetResourceInfo('MINE', 2, &id, &name, &size), 0);
	NEED(BResources("/home/Documents/bytes").InitCheck() == B_BAD_TYPE, 0);
	BResources program("/apps/single/app");
	NEED(program.InitCheck() == B_OK && program.HasResource('KMAN', 1), program.InitCheck());
	NEED(program.AddResource('MINE', 1, "x", 1) == B_OK && program.Sync() == B_NOT_ALLOWED, 0);

	// A confined program reads the database too.
	const BMessenger to = app(started(launch_of(kSingleApp)));
	BMessage ask(kAppType);
	(void)ask.AddString("type", "text/x-kit");
	(void)ask.AddString("path", "/apps/single/app");
	s = tell(to, ask, &back);
	NEED(s == B_OK && std::string(back.GetString("app", "")) == kHomeApp, s);
	NEED(std::string(back.GetString("is", "")) == B_APP_MIME_TYPE, 0);
	NEED(type.Delete() == B_OK && !type.IsInstalled(), 0);
}

void papers()
{
	int64 team = started(launch_of(kSingleApp));
	BMessenger to = app(team);
	const int64 tool = started(launch_of(kToolApp));
	const BMessenger with = app(tool);
	constexpr const char* kMine = "/home/config/cache/x-vnd.test-single/mine";
	constexpr uint32 kReads = uint32{KAOS_FS_READ} | KAOS_FS_READ_ATTR;
	NEED(makes(to, kMine) == B_OK, 0);
	BMessage back;
	status_t s = 0;

	// Its own file comes back, with the rights that its ref had.
	s = asks(to, adds(0, kSingleApp), kMine, kReads);
	NEED(s == B_OK, s);
	s = asks(to, recent_of(0), nullptr, 0, &back);
	NEED(s == B_OK && strings(back, "name") == std::vector<std::string>{"mine"}, s);
	NEED((back.GetUInt32("opens", 0) & ~uint32{KAOS_FS_EXPORT}) == kReads,
	     back.GetUInt32("opens", 0));

	// A name that it cannot open is not added: the numbers alone open nothing.
	entry_ref secret = ref_to("/home/secret", kReads);
	secret.cap = nullptr;
	BMessage names = adds(0, kSingleApp);
	(void)names.AddRef("ref", &secret);
	s = asks(to, names);
	NEED(s == B_NOT_ALLOWED, s);
	// What the user's tool adds is the tool's to see, and it sees everybody's.
	s = asks(with, adds(0, kToolApp), "/home/secret", kReads);
	NEED(s == B_OK, s);
	s = asks(to, recent_of(0), nullptr, 0, &back);
	NEED(s == B_OK && strings(back, "name") == std::vector<std::string>{"mine"}, s);
	s = asks(with, recent_of(0), nullptr, 0, &back);
	NEED(s == B_OK && (strings(back, "name") == std::vector<std::string>{"secret", "mine"}), s);
	s = asks(with, recent_of(0, 1), nullptr, 0, &back);
	NEED(s == B_OK && strings(back, "name") == std::vector<std::string>{"secret"}, s);
	// The applications that ran: for the Deskbar, and not for programs.
	s = asks(to, recent_of(2), nullptr, 0, &back);
	NEED(s == B_OK && strings(back, "name").empty(), s);
	s = asks(with, recent_of(2), nullptr, 0, &back);
	NEED(s == B_OK && strings(back, "name").size() == 2, s);
	// Another file that has the name now is not the program's.
	NEED(g_files.replace(kMine, "somebody else's", false) == B_OK, 0);
	s = asks(to, recent_of(0), nullptr, 0, &back);
	NEED(s == B_OK && strings(back, "name").empty(), s);
	s = asks(to, adds(0, kSingleApp), kMine, kReads);
	NEED(s == B_OK, s);
	BMessage reply, mine = recent_of(0);
	s = request(mine, reply);
	NEED(s == B_NOT_ALLOWED, s); // a service has no documents

	// The policy: only for the user's own tools.
	for (int32 op = 0; op < 4; op++) {
		s = asks(to, policy_of(op, "files:documents", 1));
		NEED(s == B_NOT_ALLOWED, op);
	}
	BMessage own = policy_of(0);
	s = request(own, reply);
	NEED(s == B_NOT_ALLOWED, s);
	NEED(opens(to, "/home/Documents/letter") != B_OK, 0);
	s = asks(with, policy_of(1, "files:documents", 1), nullptr, 0, &back);
	NEED(s == B_OK, s);
	BMessage whole;
	NEED(back.FindMessage("whole", &whole) == B_OK && whole.GetBool("running", false), 0);
	s = asks(with, policy_of(1, "no-such-need", 1));
	NEED(s == B_BAD_VALUE, s);
	NEED(opens(to, "/home/Documents/letter") != B_OK, 0); // from the next launch on
	end(team, to);
	team = started(launch_of(kSingleApp));
	to = app(team);
	s = opens(to, "/home/Documents/letter");
	NEED(s == B_OK, s);
	s = asks(with, policy_of(0), nullptr, 0, &back);
	NEED(s == B_OK && back.FindMessage("whole", &whole) == B_OK, s);
	BMessage all, program;
	NEED(whole.FindMessage("policy", &all) == B_OK, 0);
	bool seen = false;
	for (int32 i = 0; all.FindMessage("program", i, &program) == B_OK; i++) {
		seen = seen || (std::string(program.GetString("path", "")) == "/apps/single/app" &&
		                std::string(program.GetString("need", "")) == "files:documents" &&
		                program.GetInt32("answer", 0) == 1);
	}
	NEED(seen, 0);
	// Forgotten: it is a new program, which may not have what the old one kept.
	s = asks(with, policy_of(2));
	NEED(s == B_OK, s);
	s = asks(with, policy_of(2));
	NEED(s == B_NAME_NOT_FOUND, s);
	end(team, to);
	team = started(launch_of(kSingleApp));
	to = app(team);
	NEED(opens(to, "/home/Documents/letter") != B_OK && opens(to, kMine) != B_OK, 0);
	s = asks(to, recent_of(0), nullptr, 0, &back);
	NEED(s == B_OK && strings(back, "name").empty(), s);

	// Another registrar has the lists.
	end(tool, with);
	renew();
	const BMessenger later = app(started(launch_of(kToolApp)));
	s = asks(later, recent_of(0), nullptr, 0, &back);
	NEED(s == B_OK && (strings(back, "name") == std::vector<std::string>{"mine", "secret"}), s);
}

// ---- The end (§4.9) ----

void set_quits(const BMessenger& to, int32 how)
{
	BMessage m(kAppQuits);
	(void)m.AddInt32("how", how);
	NEED(tell(to, m) == B_OK, how);
}
void ending()
{
	Ears& e = ears();
	BMessage quiet = launch_of(kExclusiveApp);
	(void)quiet.AddBool("background", true);
	const int64 tool = started(launch_of(kToolApp));
	const int64 willing = started(launch_of(kSingleApp));
	const int64 unwilling = started(launch_of(kManyApp));
	const int64 hanging = started(launch_of(kManyApp));
	const int64 behind = started(quiet); // the newest, but it is asked in the second phase
	const BMessenger with = app(tool);
	(void)app(willing);
	(void)app(behind);
	set_quits(app(unwilling), kQuitsNever);
	set_quits(app(hanging), kQuitsNotAtAll);

	BMessage off(kShutDown), reply;
	(void)off.AddBool("reboot", false);
	(void)off.AddBool("confirm", false);
	status_t s = asks(app(willing), off);
	NEED(s == B_NOT_ALLOWED, s);
	s = request(off, reply);
	NEED(s == B_NOT_ALLOWED, s);
	const bigtime_t begun = system_time();
	BMessage m(kAppAsk);
	(void)m.AddMessage("ask", &off);
	(void)m.AddBool("later", true);
	NEED(tell(with, m) == B_OK, 0);
	s = asks(with, off);
	NEED(s == B_BUSY, s);
	BMessage late = launch_of(kHomeApp);
	s = request(late, reply);
	NEED(s == B_SHUTTING_DOWN, s);
	for (uint32 i = 0; __atomic_load_n(&e.ends, __ATOMIC_ACQUIRE) < 4; i++) {
		NEED(i < 3000, e.ends);
		(void)snooze(10'000);
	}
	NEED(e.order[0] == hanging && e.order[1] == unwilling, e.order[0]);
	NEED(e.order[2] == willing && e.order[3] == behind, e.order[2]);
	// The one that hangs had its 10 s, the one that says no needs none, and who writes its files
	// has the time for it.
	NEED(e.when[0] - begun >= 9'900'000, e.when[0] - begun);
	NEED(e.when[1] - e.when[0] < 5'000'000, e.when[1] - e.when[0]);
	NEED(e.when[2] - e.when[1] >= 90'000, e.when[2] - e.when[1]);
	service::wait_for_stop(nullptr); // `init` ends the rest, this one too
}

// ---- The services of the volume (§4.7) ----

// SERVICE by its name: how often it was started, and the team. State READY, or it waits for that.
struct Up {
	uint64_t starts = 0, team = 0;
};
Up up(const char* name, uint64_t starts)
{
	const Caller c = me();
	for (uint32 turn = 0; turn < 1500; turn++) {
		for (uint64_t i = 0; i < 48; i++) {
			c.words[0] = i;
			const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
			                                         KAOS_INIT_SERVICE, kaos_meta(1, 0), 0, 0);
			if (r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE ||
			    std::string_view(reinterpret_cast<const char*>(&c.words[6]), c.words[5]) != name) {
				continue;
			}
			if (c.words[0] == KAOS_SERVICE_READY && c.words[3] >= starts) {
				return {.starts = c.words[3], .team = c.words[2]};
			}
		}
		(void)snooze(10'000);
	}
	wrong(name, __LINE__, int64(starts));
}

// As one of them: what it was given, and what not.
void serves()
{
	const Startup& s = service::self().startup;
	const auto word = [&](uint32_t i) { return std::string(s.argument(i)); };
	NEED((s.header().flags & KAOS_STARTUP_SERVICE) != 0 &&
	         (s.header().flags & KAOS_STARTUP_BOOT) == 0,
	     s.header().flags);
	NEED(word(0) == "/system/servers/launcher" && word(2) == "word=2", s.header().argc);
	NEED(s.find("init") != nullptr && s.find("control") != nullptr && s.find("service") != nullptr,
	     0);
	NEED(s.find("domain-factory") == nullptr, 0);
	kaos_domain_info d{};
	NEED(service::kcall(KAOS_SYS_DOMAIN_INFO, s.slot(KAOS_SLOT_DOMAIN),
	                    reinterpret_cast<uint64_t>(&d))
	                 .status == KAOS_OK &&
	         d.authorities == uint32_t{KAOS_AUTH_REALTIME},
	     d.authorities);
	fs::Namespace names(s.slot(KAOS_SLOT_VFS));
	for (uint32_t i = 0; i < s.header().mount_count; i++) {
		const kaos_startup_mount& m = s.mounts()[i];
		(void)names.add_mount(s.string(m.path), uint32_t(m.volume), s.slots()[m.slot].handle,
		                      m.rights);
	}
	const auto opens_it = [&](const char* path, uint32 rights, uint32_t flags = 0) {
		fs::Fid f;
		const status_t r = names.open(me(), path, flags, rights, 0755, f);
		if (r == B_OK) {
			(void)names.close(me(), f);
		}
		return r;
	};
	NEED(opens_it("/system/marker", KAOS_FS_READ) == B_OK, 0);
	NEED(opens_it("/system/marker", KAOS_FS_WRITE) != B_OK, 0);
	const status_t made = opens_it("/var/served", KAOS_FS_WRITE, KAOS_FS_WALK_CREATE);
	NEED(made == B_OK, made);
	for (const char* const no : {"/home/secret", "/home/Documents/letter", "/apps/single/app",
	                             "/tmp", "/home/config/settings"}) {
		NEED(opens_it(no, KAOS_FS_READ) != B_OK, 0);
	}
}

// The other one: it dies before it is ready, once, and later when it is told to.
void dies()
{
	const Startup& s = service::self().startup;
	fs::Namespace names(s.slot(KAOS_SLOT_VFS));
	for (uint32_t i = 0; i < s.header().mount_count; i++) {
		const kaos_startup_mount& m = s.mounts()[i];
		(void)names.add_mount(s.string(m.path), uint32_t(m.volume), s.slots()[m.slot].handle,
		                      m.rights);
	}
	fs::Fid f;
	if (names.open(me(), "/var/died", uint32_t{KAOS_FS_WALK_CREATE} | KAOS_FS_WALK_EXCL,
	               KAOS_FS_WRITE, 0644, f) == B_OK) {
		end_team(7);
	}
	service::ready();
	while (names.open(me(), "/var/end-it", 0, KAOS_FS_READ, 0, f) != B_OK) {
		(void)snooze(20'000);
	}
	(void)names.close(me(), f);
	if (names.open(me(), "/var/ended", uint32_t{KAOS_FS_WALK_CREATE} | KAOS_FS_WALK_EXCL,
	               KAOS_FS_WRITE, 0644, f) != B_OK) {
		service::wait_for_stop(nullptr); // it has done so already
	}
}

// As the test's own service, which only looks.
void services()
{
	const Up one = up("serves", 1);
	NEED(one.starts == 1, one.starts);
	NEED(g_files.has_name("/var/served"), 0);
	NEED(!g_files.has_name("/home/config/settings/kaos_policy"), 0); // nothing was asked
	const Up two = up("dies", 2);
	NEED(two.starts == 2, two.starts);
	const auto known = [&](const BMessenger& to, const Up& which, const char* signature) {
		BMessage info(kGetInfo), reply, about;
		(void)info.AddString("signature", signature);
		const status_t s = to.SendMessage(&info, &reply);
		NEED(s == B_OK && reply.GetInt32("error", 1) == B_OK, reply.GetInt32("error", 1));
		NEED(reply.FindMessage("info", &about) == B_OK &&
		         about.GetInt64("team", 0) == int64(which.team),
		     about.GetInt64("team", 0));
	};
	known(desk(), one, "application/x-vnd.test-serves");
	known(desk(), two, "application/x-vnd.test-dies");

	// Another registrar: whoever runs goes on, and whoever ends then is started by it.
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().startup.slot(KAOS_SLOT_LOOKUP),
	                         0x600D'B1E5, kaos_meta(0, 0), 0, 0);
	kaos_handle_t badge = 0;
	const uint32_t tag =
	    registrar::messenger(me(), service::self().startup.slot(KAOS_SLOT_LOOKUP), 60'000, badge);
	NEED(tag == 0, tag);
	const BMessenger next = BPrivate::messenger_over(badge);
	known(next, one, "application/x-vnd.test-serves");
	NEED(g_files.replace("/var/end-it", "now", false) == B_OK, 0);
	const Up three = up("dies", 3);
	NEED(three.team != two.team, three.team);
	known(next, three, "application/x-vnd.test-dies");
	const Up still = up("serves", 1);
	NEED(still.starts == 1 && still.team == one.team, still.starts);
}

constexpr struct {
	const char* name;
	void (*run)();
} kScenarios[] = {{"one", one},
                  {"queue", queue},
                  {"single", single},
                  {"names", name_space},
                  {"own-exe", own_exe},
                  {"restart", restart},
                  {"services", services},
                  {"mime", types},
                  {"papers", papers},
                  {"kit", kit},
                  {"mime-classes", mime_classes},
                  {"shutdown", ending}};

} // namespace

int kaos::service::service_main()
{
	kernel_kit_begin(reinterpret_cast<uint64>(me().words), self().startup.slot(KAOS_SLOT_DOMAIN),
	                 self().support);
	if ((self().startup.header().flags & KAOS_STARTUP_BOOT) == 0) { // one of the volume's
		if (std::string_view(self().startup.argument(1)) == "dies") {
			dies();
			return 0;
		}
		serves();
		ready();
		wait_for_stop(nullptr);
		return 0;
	}
	NEED(BPrivate::storage_names() != nullptr, 0);
	g_files.share(*BPrivate::storage_names());
	for (uint32_t i = 1; i < self().startup.header().argc; i++) {
		const std::string a(self().startup.argument(i));
		for (const auto& s : kScenarios) {
			if (a == std::string("run=") + s.name) {
				s.run();
				write_log((std::string("scenario ") + s.name + ": ok").c_str());
			}
		}
	}
	return 0;
}
