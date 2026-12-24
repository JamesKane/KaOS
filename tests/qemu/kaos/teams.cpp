// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// msg.domains (LLD-04.3 §8) and conn.port (LLD-04.2 §8): two teams with the system's libbe. One is
// what the registrar will be: others register, watch it, and it hears of their end. It also has a
// port that they write to.
//
//   teams broker | server | client | mourner
#include "broker.hpp"

#include <AppDefs.h>
#include <Handler.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <kaos/messenger.h>
#include <string>
#include <vector>

namespace {

const char* g_who = "?";
int g_bad;

void check_at(bool ok, const char* what, int line, long long value)
{
	if (!ok) {
		__atomic_fetch_add(&g_bad, 1, __ATOMIC_RELAXED);
		broker::line("teams: %s: wrong: %s (line %d, %lld)\n", g_who, what, line, value);
	}
}
#define CHECK(x) check_at((x), #x, __LINE__, 0)
#define SAME(a, b)                                                                                 \
	do {                                                                                           \
		const auto value_ = (a);                                                                   \
		check_at(value_ == (b), #a " == " #b, __LINE__, (long long)value_);                        \
	} while (false)

constexpr uint32 kRegister = 'regi', kChange = 'chng', kEvent = 'evnt', kRead = 'read',
                 kWaitFor = 'wait', kEcho = 'echo';
constexpr size_t kLarge = 256 << 10;

std::vector<char> pattern(size_t size, int seed)
{
	std::vector<char> v(size);
	for (size_t i = 0; i < size; i++) {
		v[i] = char(i * 13 + (i >> 9) + size_t(seed));
	}
	return v;
}

// ---- What the registrar will be -----------------------------------------------------------------

sem_id g_gone = create_sem(0, "a client has gone");
sem_id g_mourned = create_sem(0, "somebody waits for an answer for ever");

class Registrar final : public BLooper
{
  public:
	Registrar() : BLooper("registrar"), port_(create_port(4, "for others"))
	{
		uint64 badge = 0;
		SAME(get_port_handle(port_, &badge), B_OK);
		broker::put(2, badge);
		(void)Run();
		kaos_handle_t own = 0;
		SAME(BPrivate::mint(BMessenger(this), &own), B_OK);
		broker::put(1, own);
	}
	void MessageReceived(BMessage* m) override
	{
		BMessage reply(B_REPLY);
		switch (m->what) {
		case kRegister: { // it gets a messenger that says who it is
			CHECK(m->IsSourceRemote());
			SAME(int(BPrivate::message_origin(*m).origin), int(BPrivate::Origin::grant));
			SAME(BPrivate::message_origin(*m).cookie, 0U);
			BMessenger app;
			SAME(m->FindMessenger("messenger", &app), B_OK);
			CHECK(app.IsValid() && !app.IsTargetLocal() && app.Team() == m->GetInt64("team", -1));
			next_++;
			(void)reply.AddMessenger("registrar", BPrivate::messenger_for(this, next_, true));
			(void)reply.AddInt64("team", own_team());
			SAME(m->SendReply(&reply), B_OK);
			BMessage hello(kEcho);
			SAME(app.SendMessage(&hello, this), B_OK); // it answers 'back'
			break;
		}
		case 'back':
			SAME(m->GetInt32("n", 0), 41);
			break;
		case kChange: { // by its own messenger
			SAME(BPrivate::message_origin(*m).cookie, next_);
			BMessage notice;
			(void)notice.AddInt32("value", m->GetInt32("value", 0));
			SendNotices(kEvent, &notice);
			break;
		}
		case kRead: { // so many from the port
			for (int32 i = m->GetInt32("count", 0); i > 0; i--) {
				read();
			}
			(void)reply.AddInt32("bad", bad_);
			(void)reply.AddInt32("seen", seen_);
			(void)m->SendReply(&reply);
			break;
		}
		case BPrivate::kGrantGone:
			SAME(uint64(m->GetInt64("cookie", 0)), next_);
			(void)release_sem(g_gone);
			break;
		case kWaitFor:
			(void)DetachCurrentMessage(); // nobody answers it
			(void)release_sem(g_mourned);
			break;
		default:
			BLooper::MessageReceived(m);
		}
	}

  private:
	static team_id own_team()
	{
		thread_info info;
		(void)get_thread_info(find_thread(nullptr), &info);
		return info.team;
	}
	void read()
	{
		int32 code = 0;
		static std::vector<char> buffer(kLarge);
		const ssize_t size = read_port_etc(port_, &code, buffer.data(), buffer.size(),
		                                   B_RELATIVE_TIMEOUT, 5'000'000);
		if (size < 0) {
			check_at(false, "read_port", __LINE__, size);
			return;
		}
		seen_++;
		const std::vector<char> want = pattern(size_t(size), code);
		bad_ += std::memcmp(want.data(), buffer.data(), size_t(size)) == 0 ? 0 : 1;
		last_ = code;
	}

	port_id port_;
	uint64 next_ = 0;
	int32 seen_ = 0;
	int32 bad_ = 0;
	int32 last_ = 0;
};

int server()
{
	(void)new Registrar;
	SAME(acquire_sem_etc(g_gone, 1, B_RELATIVE_TIMEOUT, 100'000'000), B_OK); // the client's end
	broker::line("teams: the client has gone\n");
	broker::put(3, broker::badge()); // any: the mourner may begin
	SAME(acquire_sem_etc(g_mourned, 1, B_RELATIVE_TIMEOUT, 100'000'000), B_OK);
	(void)snooze(50'000);
	return 0;
}

// ---- An application -----------------------------------------------------------------------------

class App final : public BLooper
{
  public:
	App() : BLooper("app") { (void)Run(); }
	void MessageReceived(BMessage* m) override
	{
		switch (m->what) {
		case kEcho: {
			BMessage back('back');
			(void)back.AddInt32("n", 41);
			SAME(m->SendReply(&back), B_OK);
			break;
		}
		case B_OBSERVER_NOTICE_CHANGE: {
			int32 what = 0;
			SAME(m->FindInt32(B_OBSERVE_WHAT_CHANGE, &what), B_OK);
			SAME(uint32(what), kEvent);
			// The registrar does not wait for a slow watcher: some may be missing.
			const int32 now = m->GetInt32("value", 0);
			check_at(now > atomic_get(&value), "notices in their order", __LINE__, now);
			atomic_set(&value, now);
			break;
		}
		default:
			BLooper::MessageReceived(m);
		}
	}
	int32 value = 0;
};

bool comes_to(int32& of, int32 value, bigtime_t within)
{
	const bigtime_t end = system_time() + within;
	while (atomic_get(&of) < value && system_time() < end) {
		(void)snooze(1000);
	}
	return atomic_get(&of) >= value;
}
status_t write(port_id to, int32 code, size_t size, bigtime_t timeout)
{
	const std::vector<char> bytes = pattern(size, code);
	return timeout == B_INFINITE_TIMEOUT
	           ? write_port(to, code, bytes.data(), size)
			   : write_port_etc(to, code, bytes.data(), size, B_RELATIVE_TIMEOUT, timeout);
}
port_id g_port;
int32 g_wrote;
status_t writer(void* code)
{
	const status_t status =
	    write(g_port, int32(reinterpret_cast<intptr_t>(code)), 100, B_INFINITE_TIMEOUT);
	(void)atomic_add(&g_wrote, status == B_OK ? 1 : 100);
	return status;
}

void ports(const BMessenger& registrar)
{
	g_port = port_for_handle(broker::get(2));
	CHECK(g_port > 0);
	const auto reads = [&](int32 count, int32 seen) {
		BMessage read(kRead);
		(void)read.AddInt32("count", count);
		BMessage reply;
		SAME(registrar.SendMessage(&read, &reply), B_OK);
		SAME(reply.GetInt32("seen", -1), seen);
		SAME(reply.GetInt32("bad", -1), 0);
	};
	int32 code = 1;
	for (const size_t size : {size_t{0}, size_t{7}, size_t{200}, kLarge}) {
		SAME(write(g_port, code++, size, B_INFINITE_TIMEOUT), B_OK);
	}
	SAME(write(g_port, code, kLarge + 1, B_INFINITE_TIMEOUT), B_BAD_VALUE);
	SAME(write(g_port, code, 10, 0), B_WOULD_BLOCK); // four are there
	const bigtime_t from = system_time();
	SAME(write(g_port, code, 10, 100'000), B_TIMED_OUT);
	CHECK(system_time() - from >= 100'000);
	reads(4, 4); // and nothing of those that were refused
	for (int i = 0; i < 4; i++) {
		SAME(write(g_port, code++, 50, 5'000'000), B_OK); // no room if one that was late came
	}
	// Two wait; one of them is killed.
	const thread_id first =
	    spawn_thread(writer, "killed", B_NORMAL_PRIORITY, reinterpret_cast<void*>(77));
	const thread_id second =
	    spawn_thread(writer, "waits", B_NORMAL_PRIORITY, reinterpret_cast<void*>(78));
	(void)resume_thread(first);
	(void)snooze(50'000);
	(void)resume_thread(second);
	(void)snooze(50'000);
	SAME(atomic_get(&g_wrote), 0);
	status_t status = 0;
	(void)kill_thread(first);
	(void)wait_for_thread(first, &status);
	reads(4, 8);
	(void)wait_for_thread(second, &status);
	SAME(status, B_OK);
	SAME(atomic_get(&g_wrote), 1);
	// The killed one's may have been delivered: it was asked for before it died.
	SAME(write(g_port, code++, 10, 1'000'000), B_OK);
	SAME(delete_port(g_port), B_OK); // here alone
	SAME(write(g_port, code, 10, 0), B_BAD_PORT_ID);
}

int client()
{
	const BMessenger by_all = BPrivate::messenger_over(broker::get(1));
	CHECK(by_all.IsValid() && !by_all.IsTargetLocal());
	auto* const app = new App;
	BMessage hello(kRegister);
	(void)hello.AddMessenger("messenger", BMessenger(app));
	thread_info info;
	(void)get_thread_info(find_thread(nullptr), &info);
	(void)hello.AddInt64("team", info.team);
	BMessage reply;
	SAME(by_all.SendMessage(&hello, &reply), B_OK);
	BMessenger registrar;
	SAME(reply.FindMessenger("registrar", &registrar), B_OK);
	SAME(registrar.Team(), reply.GetInt64("team", -1));
	SAME(registrar.Team(), by_all.Team());
	(void)app->Lock();
	SAME(app->StartWatching(registrar, kEvent), B_OK);
	app->Unlock();
	const auto change = [&](int32 value) {
		BMessage m(kChange);
		(void)m.AddInt32("value", value);
		SAME(registrar.SendMessage(&m), B_OK);
	};
	int32 last = 0;
	while (last < 200) {
		change(++last);
	}
	CHECK(comes_to(app->value, 1, 30'000'000)); // of so many there is one
	bool came = false;
	while (!came && last < 300) { // and one at a time they come
		change(++last);
		came = comes_to(app->value, last, 200'000);
	}
	CHECK(came);
	ports(registrar);
	return 0; // and with it everything that the registrar had of it
}

int mourner() // asks, and the other one dies
{
	(void)broker::get(3);
	const BMessenger to = BPrivate::messenger_over(broker::get(1));
	BMessage reply;
	SAME(to.SendMessage(kWaitFor, &reply), B_OK);
	SAME(reply.what, uint32{B_NO_REPLY});
	status_t status = B_OK;
	for (int i = 0; i < 100 && (status = to.SendMessage(kWaitFor)) == B_OK; i++) {
		(void)snooze(10'000);
	}
	SAME(status, B_BAD_PORT_ID);
	return 0;
}

} // namespace

int main(int argc, char** argv)
{
	g_who = argc == 2 ? argv[1] : "?";
	const std::string who = g_who;
	if (who == "broker") {
		broker::serve();
	}
	if (who == "done") { // it needed the others, so they have
		broker::line("teams: all have ended\n");
		return 0;
	}
	(void)(who == "server" ? server() : who == "client" ? client() : mourner());
	broker::line("teams: %s: selftest=%s\n", g_who, g_bad == 0 ? "ok" : "FAIL");
	std::_Exit(g_bad == 0 ? 0 : 1); // its loopers are still there
}
