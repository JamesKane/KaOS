// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A client of the registrar (LLD-03.4 §8), as a service of `init`: words at the lookup endpoint,
// messages at the messenger that it gets there. The scenarios are its arguments.
#include "../../../system/kits/app/transport/kernel.hpp"
#include "../../../system/servers/registrar/requests.hpp"
#include "kernel_kit.hpp"

#include <Looper.h>
#include <kaos/abi/ipc.h>
#include <kaos/lookup/lookup.hpp>
#include <kaos/messenger.h>
#include <kaos/service/service.hpp>
#include <string>
#include <vector>

namespace {

using namespace kaos;
using namespace kaos::registrar;
using service::kcall;

[[noreturn]] void wrong(const char* what, int line, uint64_t value)
{
	write_log(
	    ("asker: FAIL line " + std::to_string(line) + ": " + what + ", " + std::to_string(value))
	        .c_str());
	end_team(3);
}
#define NEED(ok, value)                                                                            \
	do {                                                                                           \
		if (!(ok)) {                                                                               \
			wrong(#ok, __LINE__, uint64_t(value));                                                 \
		}                                                                                          \
	} while (false)

Caller me()
{
	return {.words = BPrivate::message_words(), .support = service::self().support};
}
kaos_handle_t slot()
{
	return service::self().startup.slot(KAOS_SLOT_LOOKUP);
}
uint32_t ask(const std::string& name, uint32_t wait_ms, Found& found)
{
	return registrar::lookup(me(), slot(), name.c_str(), uint32_t(name.size()), wait_ms, found);
}
constexpr const char* kLoader = "application/x-vnd.kaos-loader";

// Lookups: what is ready, what is not there, what it may not have, and the wrong words.
void lookups()
{
	Found f;
	uint32_t tag = ask(kLoader, 10'000, f);
	NEED(tag == KAOS_LOOKUP_DONE && f.badge != 0 && f.generation == 1, tag);
	NEED(f.kind == KAOS_LOOKUP_KIND_WORDS, f.kind);
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, f.badge, KAOS_SERVER_PROBE, kaos_meta(0, 0), 0, 0);
	NEED(r.status == KAOS_OK && r.r1 == 0, r.status);
	Found again; // the same session, by a handle of its own
	tag = ask(kLoader, 0, again);
	NEED(tag == KAOS_LOOKUP_DONE && again.badge != f.badge, tag);
	service::close(f.badge);
	service::close(again.badge);

	tag = ask("application/x-vnd.nobody", 1000, f);
	NEED(tag == KAOS_LOOKUP_NOT_FOUND && f.badge == 0, tag);
	tag = ask("application/x-vnd.kaos-net_server", 1000, f);
	NEED(tag == KAOS_LOOKUP_NOT_ALLOWED, tag);
	tag = ask("application/x-vnd.kaos-debug_server", 1000, f);
	NEED(tag == KAOS_LOOKUP_NOT_ALLOWED, tag);
	const bigtime_t before = system_time();
	tag = ask("application/x-vnd.kaos-app_server", 300, f); // nobody has one yet
	NEED(tag == KAOS_LOOKUP_TIMED_OUT, tag);
	NEED(system_time() - before >= 300'000 && system_time() - before < 5'000'000,
	     system_time() - before);

	uint64_t* const w = me().words;
	const auto raw = [&](uint64_t operation, uint32_t words) {
		const kaos_sysret a =
		    kaos_syscall_short(KAOS_SYS_IPC_CALL, slot(), operation, kaos_meta(words, 0), 0, 0);
		NEED(a.status == KAOS_OK, a.status);
		return a.r1;
	};
	NEED(raw(KAOS_LOOKUP_PROBE, 0) == KAOS_LOOKUP_DONE && w[0] == KAOS_LOOKUP_VERSION, w[0]);
	NEED(raw(2, 2) == KAOS_LOOKUP_BAD_REQUEST, 0); // no SESSION
	for (const uint64_t length : {uint64_t{0}, uint64_t{9}, uint64_t{225}, ~uint64_t{0}}) {
		w[0] = 0;
		w[1] = length;
		w[2] = 0;
		NEED(raw(KAOS_LOOKUP_LOOKUP, 3) == KAOS_LOOKUP_BAD_REQUEST, length);
	}
	w[0] = w[1] = w[2] = 0;
	NEED(raw(KAOS_LOOKUP_CRASHED, 3) == KAOS_LOOKUP_BAD_REQUEST, 0);
	NEED(raw(KAOS_LOOKUP_RT_CONTEXT, 3) == KAOS_LOOKUP_BAD_REQUEST, 0);
}

// Seventeen waiting at once: the last one is told so, and the others are not lost.
int32 waits(void* counts)
{
	Found f;
	const uint32_t tag = ask("application/x-vnd.kaos-app_server", 1000, f);
	auto* const c = static_cast<uint32_t*>(counts);
	(void)__atomic_fetch_add(&c[tag], 1, __ATOMIC_RELAXED);
	return 0;
}
void limit()
{
	uint32_t counts[8]{};
	thread_id t[20];
	for (thread_id& x : t) {
		x = spawn_thread(waits, "waits", B_NORMAL_PRIORITY, counts);
		NEED(resume_thread(x) == B_OK, x);
	}
	for (const thread_id x : t) {
		status_t end = 0;
		(void)wait_for_thread(x, &end);
	}
	NEED(counts[KAOS_LOOKUP_LIMIT] == 4 && counts[KAOS_LOOKUP_TIMED_OUT] == 16,
	     counts[KAOS_LOOKUP_LIMIT]);
	kaos_handle_t door[17]{};
	for (uint32_t i = 0; i < 17; i++) {
		const uint32_t tag = registrar::messenger(me(), slot(), 0, door[i]);
		NEED(tag == (i < 16 ? KAOS_LOOKUP_DONE : KAOS_LOOKUP_LIMIT), tag << 8 | i);
	}
	service::close(door[3]);
	uint32_t tag = KAOS_LOOKUP_LIMIT;
	for (uint32_t i = 0; i < 500 && tag == KAOS_LOOKUP_LIMIT; i++) { // it hears of the end later
		(void)snooze(10'000);
		tag = registrar::messenger(me(), slot(), 0, door[3]);
	}
	NEED(tag == KAOS_LOOKUP_DONE, tag);
	for (kaos_handle_t& d : door) {
		service::close(d);
	}
}

BMessenger desk()
{
	kaos_handle_t badge = 0;
	uint32_t tag = KAOS_LOOKUP_LIMIT;
	for (uint32_t i = 0; i < 500 && tag == KAOS_LOOKUP_LIMIT; i++) {
		tag = registrar::messenger(me(), slot(), 10'000, badge);
		if (tag == KAOS_LOOKUP_LIMIT) {
			(void)snooze(10'000);
		}
	}
	NEED(tag == KAOS_LOOKUP_DONE, tag);
	return BPrivate::messenger_over(badge);
}
status_t request(const BMessenger& to, BMessage& message, BMessage& reply)
{
	reply.MakeEmpty();
	const status_t s = to.SendMessage(&message, &reply);
	NEED(s == B_OK, uint32_t(s));
	int32 error = 1;
	NEED(reply.FindInt32("error", &error) == B_OK, reply.what);
	return error;
}

class Ears : public BLooper
{
  public:
	Ears() : BLooper("ears") {}
	void MessageReceived(BMessage* m) override
	{
		if (m->what == kClipboardChanged) {
			(void)__atomic_fetch_add(&changed, 1, __ATOMIC_RELEASE);
		}
	}
	uint32 changed = 0;
};

// Messages: the wrong ones, the roster of nobody, and a clipboard.
void messages()
{
	const BMessenger to = desk();
	BMessage reply;
	BMessage unknown('what');
	NEED(request(to, unknown, reply) == B_BAD_VALUE, 0);
	BMessage list(kGetList);
	NEED(request(to, list, reply) == B_OK && !reply.HasInt64("team"), 0);
	BMessage info(kGetInfo);
	NEED(request(to, info, reply) == B_BAD_VALUE, 0); // of whom?
	(void)info.AddInt64("team", 12345);
	NEED(request(to, info, reply) == B_BAD_TEAM_ID, 0);
	BMessage registering(kRegister);
	(void)registering.AddString("signature", "application/x-vnd.somebody");
	NEED(request(to, registering, reply) == B_BAD_VALUE, 0); // nothing that proves it

	auto* const ears = new Ears;
	NEED(ears->Run() >= 0, 0);
	BMessage watch(kClipStartWatching);
	(void)watch.AddString("name", "system");
	(void)watch.AddMessenger("target", BMessenger(ears));
	NEED(request(to, watch, reply) == B_OK, 0);
	BMessage write(kClipWrite), text(B_MIME_DATA);
	(void)text.AddData("text/plain", B_MIME_TYPE, "KaOS", 4);
	(void)write.AddString("name", "system");
	(void)write.AddMessage("data", &text);
	NEED(request(to, write, reply) == B_OK, 0);
	const uint32 count = reply.GetUInt32("count", 0);
	NEED(count != 0, count);
	BMessage read(kClipRead), back;
	(void)read.AddString("name", "system");
	NEED(request(to, read, reply) == B_OK && reply.FindMessage("data", &back) == B_OK, 0);
	const void* data = nullptr;
	ssize_t size = 0;
	NEED(back.FindData("text/plain", B_MIME_TYPE, &data, &size) == B_OK && size == 4 &&
	         __builtin_memcmp(data, "KaOS", 4) == 0,
	     size);
	NEED(reply.GetUInt32("count", 0) == count, count);
	for (uint32_t i = 0; i < 500 && __atomic_load_n(&ears->changed, __ATOMIC_ACQUIRE) == 0; i++) {
		(void)snooze(10'000);
	}
	NEED(__atomic_load_n(&ears->changed, __ATOMIC_ACQUIRE) == 1, ears->changed);
	watch.what = kClipStopWatching;
	NEED(request(to, watch, reply) == B_OK, 0);
	NEED(request(to, watch, reply) == B_BAD_VALUE, 0); // it does not watch
	(void)ears->Lock();
	ears->Quit();
}

// The registrar ends, and another one comes: whoever calls meanwhile waits for it.
void restart()
{
	Found f;
	NEED(ask(kLoader, 10'000, f) == KAOS_LOOKUP_DONE, 0);
	service::close(f.badge);
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, slot(), 0x600D'B1E5, kaos_meta(0, 0), 0, 0);
	const uint32_t tag = ask(kLoader, 30'000, f);
	NEED(tag == KAOS_LOOKUP_DONE, tag);
	service::close(f.badge);
	messages();
}

// In the app_server's place: its first session in each life is a session, the later ones hang.
constexpr const char* kStandIn = "application/x-vnd.kaos-app_server";
constexpr uint64_t kEnd = 77;
void stand_in()
{
	service::ready();
	std::vector<uint64_t> hanging;
	uint64_t* const w = me().words;
	for (;;) {
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_RECV, service::self().endpoint, 0, 0, 0, 0);
		NEED(r.status == KAOS_OK, r.status);
		if (kaos_meta_from_kernel(r.r2) != 0) {
			continue;
		}
		if (r.r1 == kEnd) {
			end_team(5);
		}
		if (r.r1 != KAOS_SERVER_SESSION || !hanging.empty()) {
			hanging.push_back(r.r4);
			continue;
		}
		hanging.push_back(0);
		w[0] = kcall(KAOS_SYS_BADGE_MINT, service::self().endpoint, 5).r1;
		(void)kcall(KAOS_SYS_IPC_REPLY, r.r4, 0, kaos_meta(1, 1));
	}
}
int32 wants_it(void* /*unused*/)
{
	Found f;
	const uint32_t tag = ask(kStandIn, 5000, f);
	NEED(tag == KAOS_LOOKUP_TIMED_OUT, tag);
	return 0;
}
// A service that is started again, and one that takes a call and says nothing.
void renewed()
{
	Found f, next;
	uint32_t tag = ask(kStandIn, 10'000, f);
	NEED(tag == KAOS_LOOKUP_DONE && f.generation == 1 && f.kind == KAOS_LOOKUP_KIND_MESSAGES, tag);
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, f.badge, kEnd, kaos_meta(0, 0), 0, 0);
	service::close(f.badge);
	for (uint32_t i = 0; i < 2000 && next.generation != 2; i++) {
		service::close(next.badge);
		tag = ask(kStandIn, 10'000, next);
		NEED(tag == KAOS_LOOKUP_DONE, tag);
		(void)snooze(10'000);
	}
	NEED(next.generation == 2, next.generation);
	service::close(next.badge);
}
void takes() // the stand-in's one good session
{
	Found f;
	const uint32_t tag = ask(kStandIn, 10'000, f);
	NEED(tag == KAOS_LOOKUP_DONE || tag == KAOS_LOOKUP_TIMED_OUT, tag);
	service::close(f.badge);
}
void hanging()
{
	(void)snooze(500'000); // `takes` was first
	const thread_id t = spawn_thread(wants_it, "wants", B_NORMAL_PRIORITY, nullptr);
	NEED(resume_thread(t) == B_OK, t);
	(void)snooze(300'000);
	const bigtime_t before = system_time();
	Found f;
	const uint32_t tag = ask(kLoader, 3000, f);
	NEED(tag == KAOS_LOOKUP_DONE, tag);
	NEED(system_time() - before < 3'000'000, system_time() - before);
	service::close(f.badge);
	status_t end = 0;
	(void)wait_for_thread(t, &end);
}

constexpr struct {
	const char* name;
	void (*run)();
} kScenarios[] = {{"lookups", lookups}, {"limit", limit},       {"messages", messages},
                  {"restart", restart}, {"stand-in", stand_in}, {"renewed", renewed},
                  {"takes", takes},     {"hanging", hanging}};

} // namespace

int kaos::service::service_main()
{
	kernel_kit_begin(reinterpret_cast<uint64>(me().words), self().startup.slot(KAOS_SLOT_DOMAIN),
	                 self().support);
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
