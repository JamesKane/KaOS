// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Loopers, messengers and runners within one team (LLD-04.3 §8, LLD-04.1's message.reply_owner), on
// the host's threads. Sources from elsewhere are the test's own.
#include "../../../system/kits/app/looper/core.hpp"

#include <AppDefs.h>
#include <Application.h>
#include <Invoker.h>
#include <Looper.h>
#include <MessageFilter.h>
#include <MessageQueue.h>
#include <MessageRunner.h>
#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <kaos/ktest/ktest.hpp>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace BPrivate;

namespace BPrivate {
int host_open_signals();
}

namespace {

#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__) ||                               \
    (defined(__has_feature) &&                                                                     \
	 (__has_feature(thread_sanitizer) || __has_feature(address_sanitizer)))
constexpr int kLess = 10;
#else
constexpr int kLess = 1;
#endif

std::mutex g_said_lock;
std::vector<std::string> g_said;
std::atomic<int> g_stops;

void hear(const char* text)
{
	const std::lock_guard hold(g_said_lock);
	g_said.emplace_back(text);
}
void hear_stop(const char* text)
{
	hear(text);
	g_stops++;
}
// What was reported since the last call that has `text` in it.
int said(std::string_view text)
{
	const std::lock_guard hold(g_said_lock);
	const auto n = std::ranges::count_if(
	    g_said, [&](const std::string& s) { return s.find(text) != std::string::npos; });
	g_said.clear();
	return int(n);
}
struct Hear {
	Hear()
	{
		g_report = hear;
		g_stop = hear_stop;
		(void)said("");
		g_stops = 0;
	}
	~Hear()
	{
		g_report = nullptr;
		g_stop = nullptr;
	}
	Hear(const Hear&) = delete;
	Hear& operator=(const Hear&) = delete;
};

template <class F> bool until(F&& there)
{
	const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
	while (!there()) {
		if (std::chrono::steady_clock::now() > end) {
			return false;
		}
		std::this_thread::sleep_for(std::chrono::microseconds(50));
	}
	return true;
}

// Does with a message what the test says.
class Doer : public BLooper
{
  public:
	using Does = std::function<void(BMessage*, Doer&)>;
	explicit Doer(const char* name, Does does) : BLooper(name), does_(std::move(does)) {}
	~Doer() override { gone++; }
	void MessageReceived(BMessage* message) override
	{
		if (message->what == 'what' || message->what >> 8 != 0) {
			does_(message, *this);
		}
		if (CurrentMessage() == message) { // else somebody else has it now
			BLooper::MessageReceived(message);
		}
	}
	static inline std::atomic<int> gone;

  private:
	Does does_;
};
Doer* start(const char* name, Doer::Does does)
{
	auto* const d = new Doer(name, std::move(does));
	(void)d->Run();
	return d;
}
void quit(BLooper* looper)
{
	if (looper->Lock()) {
		looper->Quit();
	}
}

} // namespace

KTEST_CASE(looper, answers)
{
	BMessage kept;
	std::atomic<BMessage*> detached{};
	Doer* const d = start("answers", [&](BMessage* m, Doer& self) {
		switch (m->what) {
		case 'echo': {
			BMessage reply('back');
			(void)reply.AddInt32("n", m->GetInt32("n", 0) + 1);
			CHECK(m->WasDelivered() && !m->IsSourceRemote() && self.CurrentMessage() == m);
			CHECK(m->SendReply(&reply) == B_OK);
			if (m->GetBool("twice", false)) {
				CHECK(m->SendReply(&reply) == B_DUPLICATE_REPLY && !m->IsSourceWaiting());
			}
			break;
		}
		case 'talk': { // an answer to the answer
			BMessage reply('more');
			BMessage last;
			CHECK(m->SendReply(&reply, &last) == B_OK && last.what == 'last');
			break;
		}
		case 'keep':
			detached = self.DetachCurrentMessage();
			CHECK(self.CurrentMessage() == nullptr);
			break;
		default:
			break;
		}
	});
	const BMessenger to(d);
	CHECK(to.IsValid() && to.IsTargetLocal() && to == BMessenger(d) && to != BMessenger());
	BMessage m('echo');
	BMessage reply;
	CHECK(m.AddInt32("n", 5) == B_OK && m.SendReply(&reply) == B_BAD_REPLY && !m.WasDelivered());
	CHECK(to.SendMessage(&m, &reply) == B_OK && reply.what == 'back' && reply.IsReply() &&
	      reply.GetInt32("n", 0) == 6);
	CHECK(m.AddBool("twice", true) == B_OK && to.SendMessage(&m, &reply) == B_OK);
	// Nobody answers: the message is deleted, and says so.
	CHECK(to.SendMessage('none', &reply) == B_OK && reply.what == B_NO_REPLY);
	CHECK(to.SendMessage('talk', &reply) == B_OK && reply.what == 'more' &&
	      reply.IsSourceWaiting());
	CHECK(reply.SendReply('last') == B_OK);

	// Kept by the program: answered later, from here.
	std::thread asks([&] {
		BMessage other;
		CHECK(to.SendMessage('keep', &other) == B_OK && other.what == 'late');
		CHECK(to.SendMessage(&m, &other, B_INFINITE_TIMEOUT, 2'000'000) == B_OK);
		BMessage keep('keep');
		CHECK(to.SendMessage(&keep, &other, B_INFINITE_TIMEOUT, 1000) == B_TIMED_OUT);
		CHECK(to.SendMessage(&m, &other) == B_OK && other.what == 'back');
	});
	CHECK(until([&] { return detached != nullptr; }));
	BMessage* late = detached.exchange(nullptr);
	CHECK(late->SendReply('late') == B_OK);
	delete late;
	asks.join();
	CHECK(until([&] { return detached != nullptr; }));
	late = detached;
	CHECK(late->IsSourceWaiting() && late->SendReply('late') == B_OK); // nobody hears it
	delete late;
	quit(d);
	CHECK(!to.IsValid() && to.SendMessage('echo') == B_BAD_PORT_ID && !d->Lock() &&
	      to.SendMessage('echo', &reply) == B_BAD_PORT_ID && !to.LockTarget());
}

KTEST_CASE(looper, async_answers)
{
	std::atomic<int> back = 0;
	Doer* const server = start("server", [&](BMessage* m, Doer&) {
		CHECK(m->ReturnAddress().IsValid() && !m->IsSourceWaiting());
		BMessage reply('back');
		CHECK(m->SendReply(&reply) == B_OK);
	});
	Doer* const client = start("client", [&](BMessage* m, Doer&) {
		CHECK(m->what == 'back' && m->IsReply() && m->Previous() != nullptr &&
		      m->Previous()->what == 'askk' && m->Previous()->GetInt32("n", 0) == 9);
		back++;
	});
	BMessage m('askk');
	CHECK(m.AddInt32("n", 9) == B_OK && BMessenger(server).SendMessage(&m, client) == B_OK);
	CHECK(until([&] { return back == 1; }));
	quit(server);
	quit(client);
}

// LLD-04.1 §4.5: one debt, and only the original has it.
KTEST_CASE(message, reply_owner)
{
	Doer* const d = start("owner", [&](BMessage* m, Doer&) {
		{
			const BMessage copy(*m); // NOLINT: its end is what is tried
			CHECK_MSG(!copy.IsSourceWaiting() && m->IsSourceWaiting(), "a copy owes the answer");
			CHECK(copy.WasDelivered());
		}
		BMessage empty;
		empty = *m;
		CHECK(!empty.IsSourceWaiting() && m->IsSourceWaiting());
		if (m->what == 'move') {
			BMessage moved(std::move(*m));
			CHECK(moved.IsSourceWaiting() && !m->IsSourceWaiting() && !m->WasDelivered());
			CHECK(m->SendReply('no  ') == B_BAD_REPLY && moved.SendReply('yes ') == B_OK);
		} else if (m->what == 'mtin') { // emptied and filled, it still owes
			CHECK(m->MakeEmpty() == B_OK && m->IsSourceWaiting() && m->Append(empty) == B_OK);
			CHECK(m->IsSourceWaiting() && m->SendReply('yes ') == B_OK);
		} else if (m->what == 'over') { // written over: that is the end of it
			*m = BMessage('new ');
		}
	});
	const BMessenger to(d);
	BMessage reply;
	CHECK(to.SendMessage('move', &reply) == B_OK && reply.what == 'yes ');
	CHECK(to.SendMessage('mtin', &reply) == B_OK && reply.what == 'yes ');
	CHECK(to.SendMessage('over', &reply) == B_OK && reply.what == B_NO_REPLY);
	CHECK(to.SendMessage('copy', &reply) == B_OK && reply.what == B_NO_REPLY);
	quit(d);
}

// R-04.10: two that fill each other's queues while neither handles anything.
KTEST_CASE(looper, posts)
{
	constexpr int kPosts = 100'000 / kLess;
	std::atomic<int> seen = 0;
	std::atomic<int> refused = 0;
	Doer* loopers[2];
	std::atomic<bool> go = false;
	std::atomic<int> filled = 0;
	const auto does = [&](int me) {
		return [&, me](BMessage* m, Doer&) {
			if (m->what != 'fill') {
				CHECK(m->GetInt32("n", -1) >= 0);
				seen++;
				return;
			}
			while (!go) {
				std::this_thread::yield();
			}
			BMessage post('post');
			(void)post.AddInt32("n", 0);
			for (int i = 0; i < kPosts; i++) {
				(void)post.ReplaceInt32("n", i);
				refused += loopers[1 - me]->PostMessage(&post) == B_OK ? 0 : 1;
			}
			filled++;
			while (filled != 2) {
				std::this_thread::yield();
			}
		};
	};
	loopers[0] = start("one", does(0));
	loopers[1] = start("two", does(1));
	CHECK(loopers[0]->PostMessage('fill') == B_OK && loopers[1]->PostMessage('fill') == B_OK);
	go = true;
	CHECK(until([&] { return seen + refused == 2 * kPosts; }));
	CHECK_MSG(refused == 0, "a post within the team is refused");
	quit(loopers[0]);
	quit(loopers[1]);
}

// The program looks ahead in the queue, takes messages out, and has a loop of its own.
KTEST_CASE(looper, queue)
{
	class Own : public BLooper
	{
	  public:
		using BLooper::MessageFromPort;
	};
	auto* const l = new Own;
	for (uint32 i = 0; i < 5; i++) {
		CHECK(l->PostMessage('mov0' + i % 2) == B_OK);
	}
	BMessageQueue& q = *l->MessageQueue();
	CHECK(q.CountMessages() == 5 && l->IsMessageWaiting() &&
	      q.FindMessage('mov1', 1) == q.FindMessage(3));
	BMessage* const third = q.FindMessage(2);
	q.RemoveMessage(third);
	CHECK(q.CountMessages() == 4 && q.FindMessage(5) == nullptr &&
	      q.FindMessage('mov0', 2) == nullptr);
	delete third;
	BMessage* m = l->MessageFromPort();
	CHECK(m != nullptr && m->what == 'mov0' && !q.IsNextMessage(m));
	delete m;
	CHECK(q.Lock() && q.IsLocked());
	delete q.NextMessage();
	q.Unlock();
	q.AddMessage(new BMessage('own '));
	CHECK(q.CountMessages() == 3);
	for (int i = 0; i < 3; i++) {
		delete l->MessageFromPort(0);
	}
	CHECK(l->MessageFromPort(0) == nullptr && l->MessageFromPort(2000) == nullptr && q.IsEmpty());
	std::thread later([&] {
		std::this_thread::sleep_for(std::chrono::milliseconds(3));
		(void)l->PostMessage('late');
	});
	m = l->MessageFromPort(20'000'000);
	CHECK(m != nullptr && m->what == 'late');
	delete m;
	later.join();
	l->Quit(); // never ran
}

KTEST_CASE(looper, handlers)
{
	class Handler : public BHandler
	{
	  public:
		explicit Handler(const char* name) : BHandler(name) {}
		void MessageReceived(BMessage* m) override
		{
			seen++;
			BHandler::MessageReceived(m); // to the next
		}
		std::atomic<int> seen = 0;
	};
	std::atomic<int> looper_saw = 0;
	Handler a("a");
	Handler b("b");
	auto* const d = new Doer("handlers", [&](BMessage*, Doer&) { looper_saw++; });
	d->AddHandler(&a);
	d->AddHandler(&b);
	CHECK(d->CountHandlers() == 3 && d->HandlerAt(0) == d && d->IndexOf(&b) == 2 &&
	      a.Looper() == d && a.NextHandler() == d);
	b.SetNextHandler(&a);
	d->SetPreferredHandler(&b);
	(void)d->Run();
	CHECK(BMessenger(nullptr, d).SendMessage('pref') == B_OK && d->PostMessage('mine') == B_OK &&
	      d->PostMessage('to a', &a) == B_OK);
	CHECK(until([&] { return looper_saw == 3; }) && b.seen == 1 && a.seen == 2);
	const BMessenger to_a(&a);
	BLooper* where = nullptr;
	CHECK(to_a.Target(&where) == &a && where == d && to_a.LockTarget());
	CHECK(d->IsLocked() && d->CountLocks() == 1 && d->LockingThread() == find_thread(nullptr));
	CHECK(d->RemoveHandler(&a) && !d->RemoveHandler(&a) && a.Looper() == nullptr);
	d->Unlock();
	CHECK(!to_a.IsValid() && to_a.SendMessage('gone') == B_BAD_PORT_ID && !a.LockLooper());
	status_t status = B_OK;
	const BMessenger bad(&a, nullptr, &status);
	CHECK(status == B_MISMATCHED_VALUES && !bad.IsValid());
	CHECK(BLooper::LooperForThread(d->Thread()) == d);
	quit(d);
	CHECK(b.Looper() == nullptr);
	{
		auto* const last = new Doer("last", [](BMessage*, Doer&) {});
		auto* const c = new Handler("c");
		last->AddHandler(c);
		(void)last->Run();
		delete c; // leaves its looper by itself
		CHECK(last->Lock() && last->CountHandlers() == 1);
		last->Quit();
	}
}

KTEST_CASE(looper, filters)
{
	static std::atomic<int> dropped;
	dropped = 0;
	class Only : public BMessageFilter
	{
	  public:
		Only() : BMessageFilter(B_ANY_DELIVERY, B_LOCAL_SOURCE, 'chng') {}
		filter_result Filter(BMessage*, BHandler** target) override
		{
			*target = to;
			return B_DISPATCH_MESSAGE;
		}
		BHandler* to = nullptr;
	};
	std::string order;
	class Other : public BHandler
	{
	  public:
		explicit Other(std::string& o) : order(o) {}
		void MessageReceived(BMessage*) override { order += 'o'; }
		std::string& order;
	} other(order);
	auto* const d = new Doer("filters", [&](BMessage* m, Doer&) { order += char(m->what); });
	d->AddHandler(&other);
	auto* const only = new Only;
	only->to = &other;
	d->AddFilter(only);
	d->AddCommonFilter(new BMessageFilter('skip', [](BMessage*, BHandler**, BMessageFilter* f) {
		dropped += f->Looper() != nullptr ? 1 : 0;
		return B_SKIP_MESSAGE;
	}));
	(void)d->Run();
	for (const uint32 what : {uint32('skip'), uint32('xxxa'), uint32('chng'), uint32('xxxb')}) {
		CHECK(d->PostMessage(what) == B_OK);
	}
	BMessage reply;
	CHECK(BMessenger(d).SendMessage('xxxc', &reply) == B_OK);
	CHECK(order == "aobc" && dropped == 1);
	CHECK(d->Lock() && d->RemoveHandler(&other));
	d->Quit();
}

KTEST_CASE(looper, watching)
{
	std::atomic<int> told = 0;
	std::atomic<int> last = 0;
	Doer* const watcher = start("watcher", [&](BMessage* m, Doer&) {
		if (m->what == B_OBSERVER_NOTICE_CHANGE) {
			CHECK(m->GetInt32("v", 0) == 3 && m->GetInt32(B_OBSERVE_ORIGINAL_WHAT, 0) == 'orig');
			last = m->GetInt32(B_OBSERVE_WHAT_CHANGE, 0);
			told++;
		}
	});
	Doer* const watched = start("watched", [](BMessage* m, Doer& self) {
		if (m->what == 'tell') {
			BMessage notice('orig');
			(void)notice.AddInt32("v", 3);
			self.SendNotices(m->GetUInt32("w", 0), &notice);
		}
	});
	const BMessenger to(watched);
	const auto tell = [&](uint32 what) {
		BMessage m('tell');
		BMessage reply;
		(void)m.AddUInt32("w", what);
		return to.SendMessage(&m, &reply) == B_OK;
	};
	CHECK(watcher->StartWatching(to, 7) == B_OK && watcher->StartWatching(to, 7) == B_OK);
	CHECK(tell(7) && until([&] { return told == 1; }) && last == 7 && tell(8));
	CHECK(watcher->StartWatchingAll(to) == B_OK && tell(8) && until([&] { return told == 2; }));
	CHECK(watcher->StopWatching(to, 7) == B_OK && watcher->StopWatchingAll(to) == B_OK && tell(7));
	CHECK(watched->Lock() && !watched->IsWatched());
	CHECK(watched->StartWatching(watcher, 5) == B_OK && watched->IsWatched());
	watched->Unlock();
	CHECK(tell(5) && until([&] { return told == 3; }));
	CHECK(watched->Lock() && watched->StopWatching(watcher, 5) == B_OK &&
	      watched->StopWatching(watcher, 5) == B_BAD_HANDLER);
	watched->Unlock();
	CHECK(watcher->StartWatchingAll(to) == B_OK && tell(1) && until([&] { return told == 4; }));
	quit(watcher); // gone: it is struck off when it is next told
	CHECK(tell(1) && watched->Lock() && !watched->IsWatched());
	watched->Quit();
}

KTEST_CASE(looper, invoker)
{
	class Button : public BHandler, public BInvoker
	{
	};
	std::atomic<int> got = 0;
	Doer* const d = start("invoker", [&](BMessage* m, Doer&) {
		got += m->what == 'clic' && m->HasInt64("when") && m->HasMessenger("be:sender") ? 1 : 0;
	});
	Button b;
	CHECK(b.Invoke() == B_BAD_VALUE && b.SetMessage(new BMessage('clic')) == B_OK &&
	      b.Command() == 'clic' && b.Invoke() == B_BAD_PORT_ID);
	CHECK(b.SetTarget(d) == B_OK && b.IsTargetLocal() && b.Target() == d);
	CHECK(d->Lock());
	d->AddHandler(&b);
	d->Unlock();
	CHECK(b.Invoke() == B_OK && until([&] { return got == 1; }));
	quit(d);
}

// §4.11, each row, while others post to the loopers and take their locks.
KTEST_CASE(looper, quit)
{
	const Hear hear;
	const int signals = host_open_signals();
	Doer::gone = 0;
	int made = 0;
	std::atomic<bool> stop_it = false;
	std::atomic<BLooper*> looper{};
	std::mutex messenger_lock;
	BMessenger messenger;
	std::vector<std::thread> others;
	others.reserve(3);
	for (int i = 0; i < 3; i++) {
		others.emplace_back([&, i] {
			while (!stop_it) {
				BMessenger to;
				{
					const std::lock_guard hold(messenger_lock);
					to = messenger;
				}
				BMessage reply;
				if (i == 0) {
					(void)to.SendMessage('post');
				} else if (i == 1) {
					BLooper* const l = looper;
					if (l != nullptr && l->Lock()) { // which may be gone
						CHECK(l->CountLocks() == 1);
						l->Unlock();
					}
				} else if (to.SendMessage('answ', &reply) == B_OK) {
					CHECK(reply.what == B_NO_REPLY || reply.what == 'fine');
				}
			}
		});
	}
	for (int round = 0; round < 400 / kLess; round++) {
		std::atomic<int> before = 0;
		auto* const d = new Doer("quit", [&](BMessage* m, Doer& self) {
			if (m->what == 'befo') {
				before++;
			} else if (m->what == 'answ') {
				(void)m->SendReply('fine');
			} else if (m->what == 'self') {
				self.Quit();
				CHECK(false);
			}
		});
		made++;
		{
			const std::lock_guard hold(messenger_lock);
			messenger = BMessenger(d);
		}
		const BMessenger to(d);
		const int how = round % 5;
		if (how == 0) {
			d->Quit(); // never ran
			continue;
		}
		looper = d;
		(void)d->Run();
		for (int i = 0; i < 10; i++) {
			CHECK(to.SendMessage('befo') == B_OK);
		}
		BMessage reply;
		switch (how) {
		case 1: // from here
			CHECK(d->Lock() && d->Lock());
			d->Quit();
			CHECK(before == 10);
			break;
		case 2: // by its own thread, in a handler
			CHECK(to.SendMessage('self', &reply) == B_OK && reply.what == B_NO_REPLY &&
			      before == 10);
			break;
		case 3: // asked, with an answer
			CHECK(to.SendMessage(B_QUIT_REQUESTED, &reply) == B_OK && reply.what == B_REPLY &&
			      reply.GetBool("result", false) && reply.HasInt64("thread"));
			break;
		default: { // two at once
			std::thread two([&] { quit(d); });
			quit(d);
			two.join();
			break;
		}
		}
		CHECK(until([&] { return !to.IsValid(); }));
		looper = nullptr;
	}
	stop_it = true;
	for (std::thread& t : others) {
		t.join();
	}
	CHECK(until([&] { return Doer::gone == made; }));
	messenger = BMessenger();
	CHECK_MSG(until([&] { return host_open_signals() == signals; }),
	          "a looper's core is never freed");
	CHECK(g_stops == 0);
	auto* const d = new Doer("deleted", [](BMessage*, Doer&) {});
	(void)d->Run();
	CHECK(BMessenger(d).LockTarget());
	quit(d);
	CHECK(g_stops == 0);
}

// Who waits for the lock of a looper that goes away is told so.
KTEST_CASE(looper, lock_of_the_gone)
{
	std::atomic<int> got = 0;
	std::atomic<int> refused = 0;
	for (int round = 0; round < 200 / kLess; round++) {
		auto* const d = new Doer("gone", [](BMessage*, Doer&) {});
		const Ref<LooperCore> core = core_of(d);
		std::vector<std::thread> waiting;
		waiting.reserve(3);
		for (int i = 0; i < 3; i++) {
			waiting.emplace_back([&] {
				const status_t status = core->lock(B_INFINITE_TIMEOUT, nullptr);
				(status == B_OK ? got : refused)++;
				if (status == B_OK) {
					core->unlock();
				}
			});
		}
		CHECK(until([&] { return d->CountLockRequests() == 4; }));
		d->Quit();
		for (std::thread& t : waiting) {
			t.join();
		}
	}
	CHECK_MSG(got == 0, "the lock of a looper that is gone was given");
}

// §4.7's table (R-04.11).
KTEST_CASE(wait, cycles)
{
	const Hear hear;
	// One: a looper asks itself.
	std::atomic<status_t> own = B_OK;
	Doer* const one = start("one", [&](BMessage* m, Doer& self) {
		if (m->what == 'self') {
			BMessage reply;
			own = BMessenger(&self).SendMessage('else', &reply);
		}
	});
	BMessage reply;
	CHECK(BMessenger(one).SendMessage('self', &reply) == B_OK);
	CHECK_MSG(own == B_WOULD_DEADLOCK, "a cycle is not found");
	CHECK(said("an answer of 'one'") == 1);
	quit(one);

	// Two or three that ask each other in a ring. One of them is refused, the rest go on.
	for (const int count : {2, 3}) {
		for (int round = 0; round < 100 / kLess; round++) {
			Doer* ring[3];
			std::atomic<int> in = 0;
			std::atomic<int> refused = 0;
			std::atomic<int> answered = 0;
			for (int i = 0; i < count; i++) {
				ring[i] =
				    new Doer(("ring" + std::to_string(i)).c_str(), [&, i](BMessage* m, Doer&) {
					    if (m->what != 'goon') {
						    return;
					    }
					    in++;
					    while (in != count) {
						    std::this_thread::yield();
					    }
					    BMessage r;
					    const status_t s =
					        BMessenger(ring[(i + 1) % count]).SendMessage('else', &r);
					    (s == B_WOULD_DEADLOCK ? refused : answered)++;
				    });
			}
			for (int i = 0; i < count; i++) {
				(void)ring[i]->Run();
			}
			for (int i = 0; i < count; i++) {
				CHECK(ring[i]->PostMessage('goon') == B_OK);
			}
			if (!until([&] { return refused + answered == count; })) {
				CHECK_MSG(false, "loopers that wait for each other are not told");
				return; // they stay as they are
			}
			CHECK(refused >= 1);
			for (int i = 0; i < count; i++) {
				quit(ring[i]);
			}
		}
	}
	CHECK(said("wait for each other") >= 2);

	// A lock and an answer: this thread has `b`'s lock and asks `a`, whose handler wants `b`.
	std::atomic<bool> wants = false;
	std::atomic<int> locked = 0;
	Doer* const b = start("b", [](BMessage*, Doer&) {});
	Doer* const a = start("a", [&](BMessage* m, Doer&) {
		if (m->what == 'lock') {
			wants = true;
			locked += b->Lock() ? 1 : 0;
			b->Unlock();
		}
	});
	CHECK(b->Lock());
	CHECK(BMessenger(a).SendMessage('lock', &reply) == B_WOULD_DEADLOCK && wants);
	b->Unlock();
	CHECK(until([&] { return locked == 1; }));
	(void)said("");
	// With a time limit nobody is refused; the debug build says what happens.
	CHECK(b->Lock());
	BMessage m('lock');
	CHECK(BMessenger(a).SendMessage(&m, &reply, B_INFINITE_TIMEOUT, 50'000) == B_TIMED_OUT);
	b->Unlock();
	CHECK(until([&] { return locked == 2; }) && said("the lock of 'b'") == 1 && g_stops == 0);
	quit(a);

	// Two locks: only a debugger gets out of it. Here one lock is taken from its owner.
	Doer* const c = start("c", [](BMessage*, Doer&) {});
	const Ref<LooperCore> core = core_of(c);
	std::atomic<int> have = 0;
	const auto both = [&](BLooper* first, BLooper* second) {
		CHECK(first->Lock());
		have++;
		while (have != 2) {
			std::this_thread::yield();
		}
		CHECK(second->Lock());
		second->Unlock();
	};
	std::thread other([&] { both(c, b); });
	std::thread rescue([&] {
		CHECK(until([&] { return g_stops == 1; }));
		(void)core->unlock_fully();
	});
	both(b, c);
	b->Unlock();
	other.join();
	rescue.join();
	CHECK(said("the lock of 'c'") == 1 && g_stops == 1);
	quit(b);
	quit(c);
	// A look at `quit` too: it waits for a looper that waits for this thread's lock.
	Doer* const y = start("y", [](BMessage*, Doer&) {});
	Doer* const x = start("x", [&](BMessage*, Doer&) {
		wants = true;
		(void)y->LockWithTimeout(200'000);
		if (y->IsLocked()) {
			y->Unlock();
		}
	});
	CHECK(y->Lock() && x->Lock() && x->PostMessage('want') == B_OK);
	x->Quit();
	y->Unlock();
	CHECK(said("the end of 'x'") == 1);
	quit(y);
}

// Requests that a looper hands to a worker, while its own thread stands in line for the window that
// asks.
KTEST_CASE(wait, worker)
{
	std::mutex lock;
	std::deque<BMessage*> work;
	std::atomic<bool> done = false;
	int deadlocks = 0;
	Doer* const window = start("window", [](BMessage*, Doer&) {});
	Doer* const server = start("server", [&](BMessage* m, Doer& self) {
		BMessage* const mine = self.DetachCurrentMessage();
		const bool stand = m->what == 'line';
		{
			const std::lock_guard hold(lock);
			work.push_back(mine);
		}
		if (stand && window->Lock()) {
			window->Unlock();
		}
	});
	std::thread worker([&] {
		while (!done) {
			BMessage* m = nullptr;
			{
				const std::lock_guard hold(lock);
				if (!work.empty()) {
					m = work.front();
					work.pop_front();
				}
			}
			if (m == nullptr) {
				std::this_thread::yield();
				continue;
			}
			if (m->what == 'line') {
				CHECK(until([&] { return window->CountLockRequests() == 2 || done; }));
			}
			(void)m->SendReply('done');
			delete m;
		}
	});
	const BMessenger to(server);
	for (int i = 0; i < 20'000 / kLess; i++) {
		CHECK(window->Lock());
		BMessage reply;
		const status_t status = to.SendMessage(i % 10 == 0 ? 'line' : 'jobb', &reply);
		deadlocks += status == B_WOULD_DEADLOCK ? 1 : 0;
		window->Unlock();
		if (status == B_WOULD_DEADLOCK) {
			break;
		}
		CHECK(status == B_OK && reply.what == 'done');
		// Else the next request would wait for a thread that waits for this one.
		CHECK(until([&] { return window->CountLockRequests() == 0; }));
	}
	done = true;
	worker.join();
	quit(server);
	quit(window);
	CHECK_MSG(deadlocks == 0, "a request that a worker has is taken for a deadlock");
}

KTEST_CASE(wait, order)
{
	const Hear hear;
	Doer* const app = start("app", [](BMessage*, Doer&) {});
	Doer* const window = start("window", [](BMessage*, Doer&) {});
	Doer* const third = start("third", [](BMessage*, Doer&) {});
	const auto both = [&](BLooper* first, BLooper* second, bigtime_t timeout) {
		CHECK(first->Lock() && second->LockWithTimeout(timeout) == B_OK);
		second->Unlock();
		first->Unlock();
	};
	both(window, app, B_INFINITE_TIMEOUT); // the Kit's own order
	both(window, app, B_INFINITE_TIMEOUT);
	both(app, window, 1'000'000); // which could not have hung
	CHECK_MSG(said("two orders") == 0, "an order that cannot hang is reported");
	both(app, window, B_INFINITE_TIMEOUT); // never at the same time as the other
	CHECK(said("two orders: 'app'") == 1);
	both(app, window, B_INFINITE_TIMEOUT);
	CHECK(said("two orders") == 0); // once
	both(app, third, B_INFINITE_TIMEOUT);
	both(third, window, B_INFINITE_TIMEOUT); // window, app, third, window
	CHECK(said("two orders: 'third'") == 1);
	CHECK(window->Lock());
	BMessage reply;
	CHECK(BMessenger(app).SendMessage('sync', &reply) == B_OK);
	window->Unlock();
	CHECK(said("while it has locked 'window'") == 1);
	quit(app);
	quit(third);
	quit(window);
}

KTEST_CASE(runner, skip)
{
	std::atomic<int> beats = 0;
	std::atomic<int> waiting = -1;
	Doer* const d = start("runner", [&](BMessage* m, Doer& self) {
		if (m->what == 'stop') {
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
			waiting = self.MessageQueue()->CountMessages();
		} else if (m->what == 'beat') {
			beats++;
		}
	});
	CHECK(d->PostMessage('stop') == B_OK);
	{
		const BMessage beat('beat');
		BMessageRunner runner(BMessenger(d), beat, 10'000);
		CHECK(runner.InitCheck() == B_OK && until([&] { return waiting >= 0; }));
		CHECK_MSG(waiting == 1, "a runner's messages pile up");
		CHECK(until([&] { return beats >= 5; }));
		bigtime_t interval = 0;
		int32 count = 0;
		CHECK(runner.GetInfo(&interval, &count) == B_OK && interval == 10'000 && count == -1);
		CHECK(runner.SetInterval(5) == B_OK && runner.GetInfo(&interval, nullptr) == B_OK &&
		      interval == 1000);
		CHECK(runner.SetCount(3) == B_OK);
		CHECK(until([&] { return runner.GetInfo(nullptr, nullptr) == B_BAD_VALUE; }) &&
		      runner.SetCount(1) == B_BAD_VALUE);
	}
	const BMessage beat('beat');
	BMessageRunner early(BMessenger(d), beat, 3'600'000'000);
	const int before = beats;
	BMessageRunner soon(BMessenger(d), beat, 1000, 2); // ahead of the one that sleeps
	CHECK(until([&] { return beats >= before + 2; }));
	CHECK(BMessageRunner(BMessenger(), beat, 1000).InitCheck() == B_BAD_VALUE);
	CHECK(BMessageRunner::StartSending(BMessenger(d), &beat, 1000, 1) == B_OK);
	CHECK(until([&] { return beats >= before + 3; }));
	quit(d);
}

// ---- Sources from elsewhere ---------------------------------------------------------------------

namespace {

// A connection as the looper sees it. What `put` leaves is taken; `arm` says where to ring.
class Fake final : public Source
{
  public:
	struct Peer {
		std::mutex lock;
		std::deque<int32> ring;
		bool armed = false;
		bool ended = false;
		std::atomic<bool> closed = false;
	};
	Fake(std::shared_ptr<Peer> peer, int32 number) : peer_(std::move(peer)), number_(number) {}

	Got take(BMessage*& message) override
	{
		const std::lock_guard hold(peer_->lock);
		if (peer_->ring.empty()) {
			return peer_->ended ? Got::closed : Got::empty;
		}
		message = new BMessage('ring');
		(void)message->AddInt32("n", peer_->ring.front());
		(void)message->AddInt32("from", number_);
		peer_->ring.pop_front();
		Delivered& d = make_delivery(*message);
		d.origin = Origin::grant;
		d.counted = true;
		return Got::message;
	}
	bool arm() override
	{
		const std::lock_guard hold(peer_->lock);
		if (!peer_->ring.empty() || peer_->ended) {
			return false;
		}
		peer_->armed = true;
		return true;
	}
	void disarm() override
	{
		const std::lock_guard hold(peer_->lock);
		peer_->armed = false;
	}
	void close() override { peer_->closed = true; }

	static void put(LooperCore& core, Peer& peer, int32 n, uint32 bit)
	{
		bool ring = false;
		{
			const std::lock_guard hold(peer.lock);
			peer.ring.push_back(n);
			ring = std::exchange(peer.armed, false);
		}
		if (ring) {
			signal_raise(core.signal, uint64{1} << bit);
		}
	}

  private:
	std::shared_ptr<Peer> peer_;
	int32 number_;
};

} // namespace

// At its capacity the looper leaves the ring alone; a cold message is refused, a local one is not.
KTEST_CASE(looper, capacity)
{
	std::atomic<bool> hold_it = true;
	std::atomic<int> seen = 0;
	std::atomic<int> last = -1;
	auto* const d = new Doer("full", [&](BMessage* m, Doer&) {
		if (m->what == 'hold') {
			while (hold_it) {
				std::this_thread::yield();
			}
		} else if (m->what == 'ring') {
			CHECK(m->IsSourceRemote() && m->GetInt32("n", -1) == last + 1);
			last++;
			seen++;
		}
	});
	const Ref<LooperCore> core = core_of(d);
	const auto peer = std::make_shared<Fake::Peer>();
	for (int32 i = 0; i < 500; i++) {
		Fake::put(*core, *peer, i, 0);
	}
	CHECK(looper_add_source(*core, std::make_unique<Fake>(peer, 0)) == B_OK);
	// 200 from elsewhere are in the queue before the first is handled.
	CHECK(d->PostMessage('hold') == B_OK);
	(void)d->Run();
	const auto cold = [&] {
		auto m = std::make_unique<BMessage>('cold');
		Delivered& from = make_delivery(*m);
		from.counted = true;
		return core->post(std::move(m));
	};
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	while (cold() == B_OK) {
	}
	CHECK(cold() == B_WOULD_BLOCK && d->PostMessage('post') == B_OK);
	{
		const std::lock_guard hold(peer->lock);
		CHECK(peer->ring.size() >= 300);
	}
	hold_it = false;
	CHECK(until([&] { return seen == 500; }));
	{
		const std::lock_guard hold(peer->lock);
		peer->ended = true;
	}
	looper_source_gone(*core, nullptr); // of one that it does not have: nothing
	Fake::put(*core, *peer, 500, 0);    // the bell is what wakes it
	signal_raise(core->signal, 1);
	CHECK(until([&] { return peer->closed.load(); }) && seen == 501);
	quit(d);
	CHECK(looper_add_source(*core, std::make_unique<Fake>(peer, 0)) == B_BAD_PORT_ID);
}

// 500 connections, one of them busy: the others cost nothing. Every end is seen.
KTEST_CASE(looper, fanin)
{
	constexpr int kPeers = 500;
	constexpr int kMessages = 5'000 / kLess;
	std::atomic<int> seen = 0;
	std::vector<int32> next(kPeers, 0);
	Doer* const d = start("fanin", [&](BMessage* m, Doer&) {
		int32& n = next[size_t(m->GetInt32("from", 0))];
		CHECK(m->GetInt32("n", -1) == n);
		n++;
		seen++;
	});
	const Ref<LooperCore> core = core_of(d);
	std::vector<std::shared_ptr<Fake::Peer>> peers;
	std::vector<Source*> sources;
	for (int32 i = 0; i < kPeers; i++) {
		peers.push_back(std::make_shared<Fake::Peer>());
		auto s = std::make_unique<Fake>(peers.back(), i);
		sources.push_back(s.get());
		CHECK(looper_add_source(*core, std::move(s)) == B_OK);
	}
	const auto all_armed = [&] {
		return std::ranges::all_of(peers, [](const auto& p) {
			const std::lock_guard hold(p->lock);
			return p->armed;
		});
	};
	CHECK(until(all_armed));
	const uint64 before = g_sources_looked;
	for (int32 n = 0; n < kMessages; n++) {
		Fake::put(*core, *peers[7], n, 7);
		CHECK(until([&] { return seen == n + 1; }));
	}
	CHECK(until(all_armed));
	const uint64 looked = g_sources_looked - before;
	CHECK_MSG(looked < uint64(kMessages) * 10, "every source is looked at for each wake");
	for (int32 i = 0; i < kPeers; i++) {
		{
			const std::lock_guard hold(peers[size_t(i)]->lock);
			peers[size_t(i)]->ring.push_back(i == 7 ? kMessages : 0); // its last words
			peers[size_t(i)]->ended = true;
		}
		looper_source_gone(*core, sources[size_t(i)]);
	}
	CHECK(until([&] {
		return std::ranges::all_of(peers, [](const auto& p) { return p->closed.load(); });
	}));
	CHECK(until([&] { return seen == kMessages + kPeers; }));
	quit(d);
}

// Who wants the lock of a looper that always has work gets it (§4.6). Counted in messages, since
// the host's clock says little.
static void lock_often(kaos::ktest::Context& kt_)
{
	std::atomic<int> handled = 0;
	std::atomic<bool> stop_it = false;
	Doer* const d = start("busy", [&](BMessage* m, Doer& self) {
		if (m->what == 'work') {
			const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(200);
			while (std::chrono::steady_clock::now() < end) {
			}
			handled++;
			if (!stop_it) {
				(void)self.PostMessage('work');
			}
		}
	});
	CHECK(d->PostMessage('work') == B_OK && d->PostMessage('work') == B_OK);
	constexpr int kTimes = 200 / kLess;
	int waited = 0;
	for (int i = 0; i < kTimes; i++) {
		const int before = handled;
		const status_t status = d->LockWithTimeout(5'000'000);
		if (status != B_OK) {
			waited = kTimes * 4;
			break;
		}
		waited += handled - before;
		d->Unlock();
		std::this_thread::sleep_for(std::chrono::microseconds(300));
	}
	stop_it = true;
	// One message each time; without the way that it gives, two to twenty.
	CHECK_MSG(waited * 2 < kTimes * 3, "the looper does not let others have its lock");
	quit(d);
}
// Several times: without the fairness a host's scheduler may let the two take turns for a while.
KTEST_CASE(looper, fair)
{
	for (int i = 0; i < 5; i++) {
		lock_often(kt_);
	}
}

KTEST_CASE(application, run)
{
	class App : public BApplication
	{
	  public:
		App() : BApplication("application/x-vnd.kaos-test") {}
		void ReadyToRun() override { said += 'r'; }
		void ArgvReceived(int32 argc, char** argv) override
		{
			said += argc == 2 && argv[2] == nullptr ? argv[1] : "?";
		}
		void Pulse() override { pulses++; }
		bool QuitRequested() override
		{
			said += 'q';
			return BApplication::QuitRequested();
		}
		void MessageReceived(BMessage* m) override
		{
			if (m->what == 'slow') {
				SetPulseRate(1000);
			}
			BApplication::MessageReceived(m);
		}
		std::string said;
		std::atomic<int> pulses = 0;
	};
	{
		status_t status = B_OK;
		const BApplication bad("not a signature", &status);
		CHECK(status == B_BAD_VALUE && bad.InitCheck() == B_BAD_VALUE);
	}
	App app;
	CHECK(be_app == &app && be_app_messenger == BMessenger(&app) && app.InitCheck() == B_OK &&
	      app.IsLaunching());
	std::atomic<bool> may = false;
	class Window : public BLooper
	{
	  public:
		explicit Window(std::atomic<bool>& m) : may(m) {}
		bool QuitRequested() override { return may.exchange(true); }
		std::atomic<bool>& may;
	};
	auto* const window = new Window(may);
	(void)window->Run();
	CHECK(app.RegisterLooper(window) == B_OK && app.RegisterLooper(window) == B_ERROR &&
	      app.CountLoopers() == 2 && app.LooperAt(0) == &app);
	BMessage argv(B_ARGV_RECEIVED);
	(void)argv.AddString("argv", "me");
	(void)argv.AddString("argv", "a");
	CHECK(app.PostMessage(&argv) == B_OK);
	std::thread other([&] {
		BMessage reply;
		(void)be_app_messenger.SendMessage('slow', &reply);
		CHECK(until([&] { return app.pulses > 3; }));
		CHECK(be_app_messenger.SendMessage(B_QUIT_REQUESTED, &reply) == B_OK &&
		      !reply.GetBool("result", true)); // the window said no
		CHECK(be_app_messenger.SendMessage(B_QUIT_REQUESTED, &reply) == B_OK &&
		      reply.GetBool("result", false));
	});
	CHECK(app.Run() == find_thread(nullptr) && !app.IsLaunching() && app.said == "arqq");
	other.join();
	CHECK(app.CountLoopers() == 1);
}
