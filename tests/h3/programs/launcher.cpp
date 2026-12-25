// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A service that has the registrar start programs (LLD-03.4 §8), and asks them (app.hpp) what they
// got. The scenarios are its arguments; launch_test.cpp has the files.
#include "../../../system/kits/app/message/caps.hpp"
#include "../../../system/kits/app/transport/kernel.hpp"
#include "../../../system/servers/registrar/files.hpp"
#include "../../../system/servers/registrar/requests.hpp"
#include "../../../system/servers/registrar/server.hpp"
#include "app.hpp"
#include "kernel_kit.hpp"

#include <AppDefs.h>
#include <Entry.h>
#include <Looper.h>
#include <kaos/abi/ipc.h>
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

const BMessenger& desk()
{
	static const BMessenger to = [] {
		kaos_handle_t badge = 0;
		const uint32_t tag = registrar::messenger(
		    me(), service::self().startup.slot(KAOS_SLOT_LOOKUP), 10'000, badge);
		NEED(tag == 0, tag);
		return BPrivate::messenger_over(badge);
	}();
	return to;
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
			__atomic_store_n(&quit, m->GetInt64("team", -1), __ATOMIC_RELEASE);
		}
	}
	uint32 launched = 0;
	int64 quit = 0;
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
	for (uint32 i = 0; i < 500 && all.size() < 20; i++) {
		(void)snooze(10'000);
		all = got(to);
	}
	NEED(all.size() == 20, all.size());
	for (size_t i = 0; i < all.size(); i++) {
		NEED(all[i] == "note " + std::to_string(i), i);
	}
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
}

constexpr struct {
	const char* name;
	void (*run)();
} kScenarios[] = {{"one", one},          {"queue", queue},     {"single", single},
                  {"names", name_space}, {"own-exe", own_exe}, {"restart", restart}};

} // namespace

int kaos::service::service_main()
{
	kernel_kit_begin(reinterpret_cast<uint64>(me().words), self().startup.slot(KAOS_SLOT_DOMAIN),
	                 self().support);
	NEED(g_files.open(self().startup.slot(KAOS_SLOT_VFS)), 0);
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
