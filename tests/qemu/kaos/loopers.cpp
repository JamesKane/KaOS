// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libbe's loopers on KaOS (LLD-04.3 §8), through the kit's own headers: asking and answering,
// 5,000 posts each way, runners, watching, ends, cycles, a BApplication, the lock of a busy looper
// (looper.fair) and, last, a hook that throws (looper.throw).
#include <AppDefs.h>
#include <Application.h>
#include <MessageRunner.h>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <unwind.h>

namespace {

int g_bad;

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		__atomic_fetch_add(&g_bad, 1, __ATOMIC_RELAXED);
		std::printf("loopers: wrong: %s (line %d)\n", what, line);
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)

int32 get(const int32& of)
{
	return __atomic_load_n(&of, __ATOMIC_SEQ_CST);
}
bool comes_to(const int32& of, int32 value)
{
	const bigtime_t end = system_time() + 30'000'000;
	while (get(of) < value) {
		if (system_time() > end) {
			return false;
		}
		(void)snooze(500);
	}
	return true;
}

class Server : public BLooper
{
  public:
	explicit Server(const char* name) : BLooper(name) {}
	void MessageReceived(BMessage* m) override
	{
		switch (m->what) {
		case 'echo': {
			BMessage reply('back');
			(void)reply.AddInt32("n", m->GetInt32("n", 0) + 1);
			CHECK(m->SendReply(&reply) == B_OK);
			break;
		}
		case 'fill': // the other one's queue, while neither handles anything
			atomic_add(&filling, 1);
			while (get(filling) != 2) {
				(void)snooze(100);
			}
			for (int32 i = 0; i < kPosts; i++) {
				BMessage post('post');
				(void)post.AddInt32("n", i);
				CHECK(other->PostMessage(&post) == B_OK);
			}
			atomic_add(&filling, 1);
			while (get(filling) != 4) {
				(void)snooze(100);
			}
			break;
		case 'post':
			CHECK(m->GetInt32("n", -1) == got);
			atomic_add(&got, 1);
			break;
		case 'goon': { // each asks the other
			atomic_add(&asking, 1);
			while (get(asking) < 2) {
				(void)snooze(100);
			}
			BMessage reply;
			const status_t s = BMessenger(other).SendMessage('none', &reply);
			atomic_add(s == B_WOULD_DEADLOCK ? &refused : &let, 1);
			break;
		}
		case 'beat':
			atomic_add(&beats, 1);
			break;
		case 'work': {
			const bigtime_t end = system_time() + 1000;
			while (system_time() < end) {
			}
			atomic_add(&worked, 1);
			if (get(busy) != 0) {
				(void)PostMessage('work');
			}
			break;
		}
		case 'tell':
			SendNotices(7);
			break;
		case B_OBSERVER_NOTICE_CHANGE:
			atomic_add(&told, 1);
			break;
		default:
			BLooper::MessageReceived(m);
			break;
		}
	}
	static constexpr int32 kPosts = 5'000;
	static inline int32 filling, asking, refused, let;
	Server* other = nullptr;
	int32 got = 0;
	int32 beats = 0;
	int32 worked = 0;
	int32 busy = 1;
	int32 told = 0;
};
void quit(BLooper* looper)
{
	CHECK(looper->Lock());
	looper->Quit();
}

void two()
{
	auto* const a = new Server("a");
	auto* const b = new Server("b");
	a->other = b;
	b->other = a;
	CHECK(a->Run() > 0 && b->Run() > 0);
	const BMessenger to(a);
	BMessage reply;
	for (int32 i = 0; i < 1000; i++) {
		BMessage m('echo');
		(void)m.AddInt32("n", i);
		CHECK(to.SendMessage(&m, &reply) == B_OK && reply.GetInt32("n", 0) == i + 1);
	}
	CHECK(to.SendMessage('none', &reply) == B_OK && reply.what == B_NO_REPLY);

	CHECK(a->PostMessage('fill') == B_OK && b->PostMessage('fill') == B_OK);
	CHECK(comes_to(a->got, Server::kPosts) && comes_to(b->got, Server::kPosts));

	CHECK(a->PostMessage('goon') == B_OK && b->PostMessage('goon') == B_OK);
	const bigtime_t end = system_time() + 30'000'000;
	while (get(Server::refused) + get(Server::let) < 2 && system_time() < end) {
		(void)snooze(500);
	}
	check_at(get(Server::refused) >= 1 && get(Server::refused) + get(Server::let) == 2,
	         "two that ask each other", __LINE__);

	CHECK(b->StartWatching(to, 7) == B_OK && to.SendMessage('tell') == B_OK &&
	      comes_to(b->told, 1));
	{
		const BMessage beat('beat');
		const BMessageRunner runner(to, beat, 5'000, 10);
		CHECK(runner.InitCheck() == B_OK && comes_to(a->beats, 10));
	}
	quit(a);
	quit(b);
	CHECK(!to.IsValid() && to.SendMessage('echo') == B_BAD_PORT_ID);
}

// Whoever wants the lock of a looper that always has work gets it soon.
void fair()
{
	auto* const s = new Server("busy");
	CHECK(s->Run() > 0 && s->PostMessage('work') == B_OK && s->PostMessage('work') == B_OK);
	constexpr int32 kTimes = 200;
	int32 waited = 0;
	for (int32 i = 0; i < kTimes && waited < kTimes * 4; i++) {
		const int32 before = get(s->worked);
		if (s->LockWithTimeout(2'000'000) != B_OK) {
			waited = kTimes * 4;
			break;
		}
		waited += get(s->worked) - before;
		s->Unlock();
		(void)snooze(1500);
	}
	std::printf("loopers: %d messages in %d waits for the lock\n", int(waited), int(kTimes));
	check_at(waited < kTimes * 4, "the looper does not let others have its lock", __LINE__);
	__atomic_store_n(&s->busy, 0, __ATOMIC_SEQ_CST);
	quit(s);
}

void ends()
{
	for (int i = 0; i < 100; i++) {
		auto* const s = new Server("end");
		const BMessenger to(s);
		if (i % 4 != 0) {
			CHECK(s->Run() > 0 && to.SendMessage('none') == B_OK);
		}
		if (i % 2 == 0) {
			s->LockLooper();
			s->Quit();
		} else {
			BMessage reply;
			CHECK(to.SendMessage(B_QUIT_REQUESTED, &reply) == B_OK &&
			      reply.GetBool("result", false));
			for (int n = 0; to.IsValid() && n < 10'000; n++) {
				(void)snooze(500);
			}
		}
		CHECK(!to.IsValid());
	}
}

class App : public BApplication
{
  public:
	App() : BApplication("application/x-vnd.kaos-test-loopers") {}
	void ReadyToRun() override
	{
		ready = true;
		CHECK(be_app_messenger.IsTargetLocal() && PostMessage(B_QUIT_REQUESTED) == B_OK);
	}
	bool ready = false;
};

// ---- A hook that throws ------------------------------------------------------------------------

[[gnu::noinline]] void throws(int32 what)
{
	if (what != 0) {
		throw std::runtime_error("thrown in a hook");
	}
}
class Thrower : public BLooper
{
  public:
	void MessageReceived(BMessage* m) override
	{
		throws(int32(m->what));
		BLooper::MessageReceived(m);
	}
};
_Unwind_Reason_Code look(_Unwind_Context* at, void* found)
{
	void* const function =
	    _Unwind_FindEnclosingFunction(reinterpret_cast<void*>(_Unwind_GetIP(at) - 1));
	*static_cast<bool*>(found) |= function == reinterpret_cast<void*>(&throws);
	return _URC_NO_REASON;
}
// A crash report shows the stack as it is now.
[[noreturn]] void terminated()
{
	bool found = false;
	(void)_Unwind_Backtrace(look, &found);
	check_at(found, "the hook that threw is not on the stack any more", __LINE__);
	std::printf("loopers: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	(void)std::fflush(stdout);
	std::_Exit(g_bad == 0 ? 0 : 1);
}

} // namespace

int main(int argc, char**)
{
	if (argc > 1) { // looper.fair alone
		fair();
		std::printf("loopers: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
		return g_bad == 0 ? 0 : 1;
	}
	two();
	ends();
	{
		App app;
		CHECK(app.Run() == find_thread(nullptr) && app.ready);
	}
	(void)std::set_terminate(terminated);
	auto* const t = new Thrower;
	CHECK(t->Run() > 0 && t->PostMessage('thro') == B_OK);
	(void)snooze(30'000'000);
	std::printf("loopers: selftest=FAIL (nothing was thrown)\n");
	return 1;
}
