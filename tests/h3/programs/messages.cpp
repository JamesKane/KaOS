// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Teams that send each other messages (LLD-04.2 §8, LLD-04.3 §8): libbe's own sources, and some
// that speak its protocol by hand, and badly.
#include "messages.hpp"

#include "../../../system/kits/app/transport/closing.hpp"
#include "../../../system/kits/app/transport/team.hpp"
#include "kernel_kit.hpp"

#include <AppDefs.h>
#include <Handler.h>
#include <Looper.h>
#include <Message.h>
#include <MessageQueue.h>
#include <Messenger.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <kaos/abi/calls.h>
#include <kaos/abi/syscall.h>
#include <kaos/ring/user_world.hpp>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace BPrivate;
using namespace messages;
using World = kaos::ring::UserWorld;

namespace {

uint64 g_argument;
kaos_handle_t g_test;

[[noreturn]] void failed(const char* file, int line, const char* what, long long value)
{
	const char* const name = std::strrchr(file, '/');
	char text[300];
	(void)std::snprintf(text, sizeof text, "FAIL %s:%d: %s (%lld)",
	                    name == nullptr ? file : name + 1, line, what, value);
	write_log(text);
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, g_test, kFailed, 0, 0, 0);
	end_team(1);
}
#define NEED(c) ((c) ? (void)0 : failed(__FILE__, __LINE__, #c, 0))
#define SAME(a, b)                                                                                 \
	do {                                                                                           \
		const auto value_ = (a);                                                                   \
		if (value_ != (b)) {                                                                       \
			failed(__FILE__, __LINE__, #a " == " #b, (long long)value_);                           \
		}                                                                                          \
	} while (false)
void say(const std::string& text)
{
	write_log(text.c_str());
}

// ---- The test, which knows everybody ------------------------------------------------------------

void put_handle(uint64 key, kaos_handle_t badge)
{
	Letter letter;
	letter.add(key);
	letter.add_cap(badge);
	NEED(call(g_test, kPut, letter, kForEver).ok());
}
void put(uint64 key, const BMessenger& messenger)
{
	kaos_handle_t badge = 0;
	SAME(mint(messenger, &badge), B_OK);
	put_handle(key, badge);
	close_handle(badge);
}
kaos_handle_t get_handle(uint64 key)
{
	Letter letter;
	letter.add(key);
	NEED(call(g_test, kGet, letter, kForEver).ok() && letter.caps == 1);
	return letter.take(0).leave();
}
void forget(uint64 key)
{
	Letter letter;
	letter.add(key);
	NEED(call(g_test, kForget, letter, kForEver).ok());
}
BMessenger get(uint64 key)
{
	const BMessenger m = messenger_over(get_handle(key));
	NEED(m.IsValid() && !m.IsTargetLocal());
	return m;
}

// ---- A looper that does what the test says ------------------------------------------------------

using Body = std::function<void(BMessage&)>;

class Doer final : public BHandler
{
  public:
	explicit Doer(Body body) : BHandler("doer"), body_(std::move(body)) {}
	void MessageReceived(BMessage* message) override { body_(*message); }

  private:
	Body body_;
};
class Server final : public BLooper
{
  public:
	explicit Server(Body body, const char* name = "server") : BLooper(name), body_(std::move(body))
	{
		(void)Run();
	}
	void MessageReceived(BMessage* message) override { body_(*message); }
	bool QuitRequested() override { return true; }
	BHandler* with(Body body)
	{
		auto* const h = new Doer(std::move(body));
		(void)Lock();
		AddHandler(h);
		Unlock();
		return h;
	}

  private:
	Body body_;
};

// Ends when somebody says so.
struct Gate {
	uint32 word = 0;
	void open()
	{
		__atomic_store_n(&word, 1, __ATOMIC_RELEASE);
		word_wake_all(&word);
	}
	void wait()
	{
		while (__atomic_load_n(&word, __ATOMIC_ACQUIRE) == 0) {
			(void)word_wait(&word, 0, kForEver);
		}
	}
};

kaos_koid_t koid_of(kaos_handle_t handle)
{
	kaos_cap_info info{};
	NEED(facts_of(handle, info));
	return info.koid;
}

// Bytes that say where they are.
std::vector<uint8> pattern(size_t size)
{
	std::vector<uint8> bytes(size);
	for (size_t i = 0; i < size; i++) {
		bytes[i] = uint8(i * 7 + (i >> 8));
	}
	return bytes;
}
bool has_pattern(const BMessage& message, size_t size)
{
	const void* data = nullptr;
	ssize_t length = 0;
	return message.FindData("bytes", B_RAW_TYPE, &data, &length) == B_OK &&
	       size_t(length) == size &&
	       (size == 0 || std::memcmp(data, pattern(size).data(), size) == 0);
}

// ---- conn.ask -----------------------------------------------------------------------------------

constexpr uint32 kSum = 'sum ', kGive = 'give', kNone = 'none', kLate = 'late', kWork = 'work',
                 kEnd = 'end ', kDie = 'die ';

void give(BMessage& to, int32 size, int32 handles)
{
	const auto bytes = pattern(size_t(size));
	SAME(to.AddData("bytes", B_RAW_TYPE, bytes.data(), size), size == 0 ? B_BAD_VALUE : B_OK);
	for (int32 i = 0; i < handles; i++) {
		const Handle signal(signal_create());
		SAME(to.AddHandle("signals", signal.get()), B_OK);
		(void)to.AddInt64("koids", int64(koid_of(signal.get())));
	}
}
void check_given(const BMessage& m, int32 size, int32 handles)
{
	NEED(size == 0 || has_pattern(m, size_t(size)));
	for (int32 i = 0; i < handles; i++) {
		kaos_handle_t handle = 0;
		SAME(m.FindHandle("signals", i, &handle), B_OK);
		int64 koid = 0;
		SAME(m.FindInt64("koids", i, &koid), B_OK);
		NEED(koid_of(handle) == kaos_koid_t(koid));
	}
	NEED(!m.HasHandle("signals", handles));
}

status_t answer_later(void* argument)
{
	auto* const message = static_cast<BMessage*>(argument);
	(void)snooze(20'000);
	BMessage reply(kWork);
	SAME(message->SendReply(&reply), B_OK);
	SAME(message->SendReply(&reply), B_DUPLICATE_REPLY);
	delete message;
	return B_OK;
}

void ask_server()
{
	static Gate end; // the looper may still be in open() when this returns
	Server* server = nullptr;
	server = new Server([&](BMessage& m) {
		NEED(m.WasDelivered() && m.IsSourceRemote());
		BMessage reply(m.what);
		switch (m.what) {
		case kSum:
			NEED(m.IsSourceWaiting());
			(void)reply.AddInt32("sum", m.GetInt32("a", 0) + m.GetInt32("b", 0));
			SAME(m.SendReply(&reply), B_OK);
			break;
		case kGive:
			check_given(m, m.GetInt32("size", 0), m.GetInt32("handles", 0));
			give(reply, m.GetInt32("size", 0), m.GetInt32("handles", 0));
			SAME(m.SendReply(&reply), B_OK);
			break;
		case kNone:
			break;
		case kLate:
			(void)snooze(300'000);
			SAME(m.SendReply(&reply), B_OK);
			break;
		case kWork: {
			BMessage* const mine = server->DetachCurrentMessage();
			(void)resume_thread(spawn_thread(answer_later, "worker", B_NORMAL_PRIORITY, mine));
			break;
		}
		case kEnd:
			end.open();
			break;
		default:
			NEED(false);
		}
	});
	put(1, BMessenger(server));
	end.wait();
}
void ask_client()
{
	const BMessenger to = get(1);
	to.SetConnection(g_argument != 0);
	NEED(to.Team() > 0 && to.Team() != own_team());
	BMessage reply;
	for (int32 i = 0; i < 30; i++) {
		BMessage sum(kSum);
		(void)sum.AddInt32("a", i);
		(void)sum.AddInt32("b", 100);
		SAME(to.SendMessage(&sum, &reply), B_OK);
		NEED(reply.what == kSum && reply.GetInt32("sum", 0) == 100 + i && reply.IsReply());
	}
	for (const int32 size : {0, 8, 100, 150, 200, 230, 250, 1500, 4000, 5000, 100'000}) {
		for (const int32 handles : {0, 1, 2, 3, 4, 100}) {
			BMessage m(kGive);
			(void)m.AddInt32("size", size);
			(void)m.AddInt32("handles", handles);
			give(m, size, handles);
			if (const status_t status = to.SendMessage(&m, &reply); status != B_OK) {
				say("size " + std::to_string(size) + ", handles " + std::to_string(handles));
				SAME(status, B_OK);
			}
			SAME(reply.what, kGive);
			check_given(reply, size, handles);
		}
	}
	SAME(to.SendMessage(kNone, &reply), B_OK);
	SAME(reply.what, uint32{B_NO_REPLY});
	BMessage late(kLate);
	SAME(to.SendMessage(&late, &reply, 50'000, 50'000), B_TIMED_OUT);
	SAME(to.SendMessage(kWork, &reply), B_OK);
	SAME(reply.what, kWork);
	SAME(to.SendMessage(kEnd), B_OK);
}

// ---- conn.order, looper.order -------------------------------------------------------------------

constexpr uint32 kStep = 'step', kCount = 'cnt?', kFresh = 'new?', kHold = 'hold';
constexpr int32 kSteps = 1200;

void order_server() // for as many clients as the argument says
{
	static Gate end; // the looper may still be in open() when this returns
	std::map<int64, int32> next;
	std::atomic<uint64> ended = 0;
	Server* server = nullptr;
	BHandler* second = nullptr;
	const Body body = [&](BMessage& m) {
		const int64 who = m.GetInt64("who", 0);
		switch (m.what) {
		case kStep: {
			const int32 n = m.GetInt32("n", -1);
			if (n != next[who]) {
				failed(__FILE__, __LINE__, "a message overtook another", n - next[who]);
			}
			next[who]++;
			NEED(!m.HasData("bytes", B_RAW_TYPE) || has_pattern(m, size_t(m.GetInt32("size", 0))));
			break;
		}
		case kFresh: { // another badge for the second handler
			BMessage reply(kFresh);
			(void)reply.AddMessenger("to",
			                         messenger_for(second, uint64(m.GetInt32("n", 1)), false));
			SAME(m.SendReply(&reply), B_OK);
			break;
		}
		case kHold:
			(void)snooze(bigtime_t{m.GetInt32("ms", 1)} * 1000);
			break;
		case kCount: {
			BMessage reply(kCount);
			(void)reply.AddInt32("n", next[who]);
			SAME(m.SendReply(&reply), B_OK);
			break;
		}
		case kEnd:
			if (++ended == g_argument) {
				end.open();
			}
			break;
		default:
			NEED(false);
		}
	};
	server = new Server(body);
	second = server->with(body);
	put(1, BMessenger(server));
	end.wait();
}
std::atomic<int> g_disturbed;
status_t disturber(void* argument) // holds the ring now and then
{
	const BMessenger to = *static_cast<const BMessenger*>(argument);
	BMessage hold(kHold);
	(void)hold.AddInt32("ms", 1); // meanwhile the ring fills
	const auto bytes = pattern(3000);
	(void)hold.AddData("bytes", B_RAW_TYPE, bytes.data(), ssize_t(bytes.size()));
	while (g_disturbed == 0) {
		(void)to.SendMessage(&hold, BMessenger(), 0);
	}
	return B_OK;
}
void order_client()
{
	const BMessenger first = get(1);
	BMessenger second;
	std::mt19937 random(uint32(own_team()) * 77 + uint32(g_argument));
	const int64 who = own_team();
	const thread_id other =
	    spawn_thread(disturber, "disturber", B_NORMAL_PRIORITY, const_cast<BMessenger*>(&first));
	if (g_argument == 2) {
		(void)resume_thread(other);
	}
	BMessage reply;
	for (int32 n = 0; n < kSteps; n++) {
		if (random() % 40 == 0) {
			BMessage fresh(kFresh);
			(void)fresh.AddInt32("n", 1 + n);
			SAME(first.SendMessage(&fresh, &reply), B_OK);
			SAME(reply.FindMessenger("to", &second), B_OK);
			NEED(second.IsValid());
		}
		if (g_argument != 2 && random() % 60 == 0) { // so that something is still in the ring
			BMessage hold(kHold);
			(void)hold.AddInt32("ms", 5);
			SAME(first.SendMessage(&hold, BMessenger()), B_OK);
		}
		if (g_argument != 2 && random() % 100 == 0) {
			(void)snooze(random() % 2 == 0 ? 3'000'000 : 50'000'000);
		}
		BMessage m(kStep);
		(void)m.AddInt64("who", who);
		(void)m.AddInt32("n", n);
		if (random() % 8 == 0) {
			const int32 size = random() % 10 == 0 ? 20'000 : int32(random() % 4000 + 1);
			(void)m.AddInt32("size", size);
			(void)m.AddData("bytes", B_RAW_TYPE, pattern(size_t(size)).data(), size);
		}
		const BMessenger& to = second.IsValid() && random() % 2 == 0 ? second : first;
		SAME(to.SendMessage(&m, random() % 4 == 0 ? BMessenger() : first), B_OK);
	}
	BMessage count(kCount);
	(void)count.AddInt64("who", who);
	SAME(first.SendMessage(&count, &reply), B_OK);
	SAME(reply.GetInt32("n", 0), kSteps);
	g_disturbed = 1;
	SAME(first.SendMessage(kEnd), B_OK);
}

// ---- conn.last-words ----------------------------------------------------------------------------

void words_server()
{
	static Gate end; // the looper may still be in open() when this returns
	static Gate held;
	static std::atomic<int32> seen = 0;
	auto* const server = new Server([&](BMessage& m) {
		if (m.what == kHold) { // until all is said, and nobody is there any more
			const Handle any(signal_create());
			put_handle(3, any.get());
			held.wait();
		} else if (m.what == kStep) {
			SAME(m.GetInt32("n", -1), seen.load());
			seen++;
		} else {
			NEED(m.what == kEnd);
			end.open();
		}
	});
	put(1, BMessenger(server));
	close_handle(get_handle(2)); // from the client, just before its end
	for (int i = 0; i < 1000 && (g_argument == 0 ? g_senders_gone == 0 : i < 5); i++) {
		(void)snooze(10'000);
	}
	NEED(g_argument == 1 || g_senders_gone == 1);
	held.open();
	for (int i = 0; i < 100 && __atomic_load_n(&end.word, __ATOMIC_ACQUIRE) == 0; i++) {
		(void)snooze(100'000);
	}
	if (seen != 50) {
		failed(__FILE__, __LINE__, "last words were lost", seen);
	}
	(void)snooze(1'000'000);
	SAME(count_grants(), 0U);
}
void words_client()
{
	{
		const BMessenger to = get(1);
		forget(1); // so that this is the only one
		to.SetConnection(true);
		SAME(to.SendMessage(kHold), B_OK);
		close_handle(get_handle(3)); // it looks at the ring no more
		for (int32 n = 0; n < 50; n++) {
			BMessage m(kStep);
			(void)m.AddInt32("n", n);
			SAME(to.SendMessage(&m), B_OK);
		}
		SAME(to.SendMessage(kEnd), B_OK);
	}
	const Handle any(signal_create());
	put_handle(2, any.get());
	if (g_argument == 1) {
		(void)snooze(3'000'000);
	}
}

// ---- conn.hung-peer -----------------------------------------------------------------------------

struct RawEndpoint {
	kaos_handle_t endpoint = kaos_syscall(KAOS_SYS_ENDPOINT_CREATE, 64, 0, 0, 0, 0, 0).r1;
	kaos_handle_t badge(uint64 value) const
	{
		const kaos_sysret r = kaos_syscall(KAOS_SYS_BADGE_MINT, endpoint, value, 0, 0, 0, 0);
		SAME(r.status, uint64{KAOS_OK});
		return r.r1;
	}
};

void hung()
{
	const RawEndpoint e;
	put_handle(1, e.badge(5));
	for (;;) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, e.endpoint, 0, 0, 0, 0);
		if (r.status == KAOS_OK && kaos_meta_from_kernel(r.r2) != 0) {
			return; // the client's end; the test has its own badge
		}
	}
}
void hung_client()
{
	const BMessenger to = get(1);
	const bigtime_t begin = system_time();
	for (int i = 0; i < 100; i++) {
		BMessage notice('note');
		NEED(to.SendMessage(&notice, BMessenger(), 0) != B_OK);
	}
	const bigtime_t took = system_time() - begin;
	if (took >= 60'000) {
		failed(__FILE__, __LINE__, "a team that hangs holds its senders up", took);
	}
	BMessage reply;
	for (const bigtime_t time : {30'000, 200'000, 3'000'000}) {
		BMessage m('wait');
		bigtime_t from = system_time();
		SAME(to.SendMessage(&m, BMessenger(), time), B_TIMED_OUT);
		NEED(system_time() - from <= time + 40'000);
		from = system_time();
		SAME(to.SendMessage(&m, &reply, time, time), B_TIMED_OUT);
		NEED(system_time() - from >= 2 * time && system_time() - from <= 2 * time + 40'000);
	}
}

// ---- By hand ------------------------------------------------------------------------------------

// The sending side of a connection, which keeps to no rule of its own.
struct RawSender {
	RawEndpoint own;
	Shape shape;
	Region mine_at{shape.send_slots, shape.send_arena};
	Region theirs_at{shape.reply_slots, shape.reply_arena};
	Handle region, readable, signal, my_bell, bell, badge;
	Mapping mine, theirs;
	uint32 route = 0;
	uint64 tail = 0;

	uint64 connect(kaos_handle_t to)
	{
		SAME(make_memory(mine_at.bytes, region, mine), B_OK);
		SAME(copy_with(region.get(), kReadOnlyGrant, readable), B_OK);
		signal = Handle(signal_create());
		SAME(make_bell(signal.get(), 1, my_bell), B_OK);
		(void)kaos::ring::Producer<World>::format(mine.at(), mine_at.producer, kSlotSize,
		                                          shape.send_slots, kSendFormat);
		(void)kaos::ring::Consumer<World>::format(mine.at(mine_at.consumer), Region::kConsumerPart);
		const Handle own_badge(own.badge(1));
		Letter letter;
		letter.add(kWireVersion);
		letter.add(uint64{shape.reply_slots} << 32 | shape.send_slots);
		letter.add(uint64{shape.reply_arena} << 32 | shape.send_arena);
		letter.add_cap(readable.get());
		letter.add_cap(my_bell.get());
		letter.add_cap(own_badge.get());
		const Called called = call(to, kConnect, letter, kForEver);
		if (called.ok() && called.tag == kDone) {
			SAME(letter.count, 5U);
			route = uint32(letter.words[1]);
			SAME(map_theirs(letter.take(0).get(), theirs_at.bytes, theirs), B_OK);
			bell = letter.take(1);
			badge = letter.take(2);
		}
		SAME(called.status, uint64{KAOS_OK});
		return called.tag;
	}
	void slot(const SendSlot& s)
	{
		World::copy(mine.at(KAOS_RING_OFF_SLOTS + (tail % shape.send_slots) * kSlotSize), &s,
		            sizeof s);
		World::store(mine.at(kaos::ring::layout::tail), ++tail, kaos::sync::Order::release);
		ring(bell);
	}
	uint64 state() const
	{
		return World::load(theirs.at(theirs_at.state), kaos::sync::Order::acquire);
	}
	uint64 head() const
	{
		return World::load(theirs.at(theirs_at.consumer + kaos::ring::layout::head),
		                   kaos::sync::Order::acquire);
	}
	void message(const BMessage& m, uint32 id, uint32 deposit = 0)
	{
		FlatOut flat;
		DeliveryOut out;
		out.route = route;
		out.reply_id = id;
		out.flags = id != 0 ? kReplyWanted : 0;
		SAME(flatten(m, out, flat), B_OK);
		const uint32 at = uint32(tail % 4) * shape.send_piece();
		std::memcpy(mine.at(mine_at.arena + at), flat.bytes->data(), flat.bytes->size());
		SendSlot s{};
		s.kind = kSlotMessage;
		s.offset = at;
		s.size = flat.bytes->size();
		s.deposit = deposit;
		slot(s);
	}
	bool until(const std::function<bool()>& what, int ms = 2000) const
	{
		for (int i = 0; i < ms && !what(); i++) {
			(void)snooze(1000);
		}
		return what();
	}
};

// ---- conn.hostile-asker -------------------------------------------------------------------------

void quick_server()
{
	static Gate end; // the looper may still be in open() when this returns
	bigtime_t longest = 0;
	auto* const server = new Server([&](BMessage& m) {
		if (m.what == kEnd) {
			end.open();
			return;
		}
		BMessage reply(kGive);
		give(reply, m.GetInt32("size", 100), 2);
		const bigtime_t from = system_time();
		(void)m.SendReply(&reply);
		longest = std::max(longest, system_time() - from);
	});
	put(1, BMessenger(server));
	end.wait();
	say("longest answer: " + std::to_string(longest) + " us");
	if (longest >= 500'000) {
		failed(__FILE__, __LINE__, "who asks holds the looper up", longest);
	}
}
void deaf_asker()
{
	const Handle to(get_handle(1));
	RawSender raw; // its own endpoint takes no call
	SAME(raw.connect(to.get()), uint64{kDone});
	for (uint32 i = 1; i <= kReplySlots; i++) {
		NEED(raw.until([&] { return raw.tail - raw.head() < 4 || raw.state() != kOpen; }));
		BMessage m(kGive);
		(void)m.AddInt32("size", i % 3 == 0 ? 200'000 : 1000);
		raw.message(m, i);
	}
	NEED(raw.until([&] { return raw.head() == raw.tail; }));
	NEED(raw.state() == kOpen);
	raw.message(BMessage(kGive), 99); // one too many
	NEED(raw.until([&] { return raw.state() == kGone; }));
	SAME(get(1).SendMessage(kEnd), B_OK);
}

// ---- conn.fuzz ----------------------------------------------------------------------------------

constexpr int kRounds = 60;

void fuzz_server()
{
	static Gate end; // the looper may still be in open() when this returns
	auto* const server = new Server([&](BMessage& m) {
		// Reads everything that it was given.
		if (m.what == kEnd) {
			end.open();
			return;
		}
		char* name = nullptr;
		type_code type = 0;
		int32 count = 0;
		uint64 sum = 0;
		for (int32 i = 0; m.GetInfo(B_ANY_TYPE, i, &name, &type, &count) == B_OK; i++) {
			for (int32 k = 0; k < count; k++) {
				const void* data = nullptr;
				ssize_t size = 0;
				if (m.FindData(name, type, k, &data, &size) == B_OK) {
					for (ssize_t b = 0; b < size; b++) {
						sum += static_cast<const uint8*>(data)[b];
					}
				}
			}
		}
		BMessage reply(kSum);
		(void)reply.AddInt64("sum", int64(sum));
		if (m.IsSourceWaiting()) {
			(void)m.SendReply(&reply);
		}
	});
	g_report = [](const char*) {}; // each round has its line
	put(1, BMessenger(server));
	end.wait();
}
BMessage fuzz_message(std::mt19937& random)
{
	BMessage m(random() % 2 == 0 ? kStep : kGive);
	for (uint32 i = random() % 6; i > 0; i--) {
		const std::string text(random() % 60, 'x');
		(void)m.AddString("text", text.c_str());
		(void)m.AddInt32("n", int32(random()));
		(void)m.AddRect("where", BRect(1, 2, 3, 4));
	}
	return m;
}
struct Flips {
	uint32* word;
	std::atomic<bool> over = false;
};
status_t flips(void* argument) // a word that is now this and now that
{
	auto& f = *static_cast<Flips*>(argument);
	const uint32 was = __atomic_load_n(f.word, __ATOMIC_RELAXED);
	while (!f.over) {
		__atomic_store_n(f.word, 0x7FFFFF00, __ATOMIC_RELAXED);
		__atomic_store_n(f.word, was, __ATOMIC_RELAXED);
	}
	return B_OK;
}
void change_while_read(kaos_handle_t to, std::mt19937& random)
{
	BMessage m(kStep);
	for (int i = 0; i < 40; i++) {
		(void)m.AddString("text", i % 2 == 0 ? "a text" : "another one");
	}
	for (int round = 0; round < 40; round++) {
		RawSender raw;
		if (raw.connect(to) != kDone) {
			(void)snooze(3'000'000);
			continue;
		}
		raw.message(m, 0);
		NEED(raw.until([&] { return raw.head() == raw.tail; }));
		auto* const words = reinterpret_cast<uint32*>(raw.mine.at(raw.mine_at.arena));
		const uint32 size = reinterpret_cast<const FlatHeader*>(words)->total_size;
		const uint32 head = (sizeof(FlatHeader) + sizeof(FlatField)) / 4;
		Flips f{.word = words + raw.shape.send_piece() / 4 + head + random() % (size / 4 - head)};
		// The next one lies in the second piece.
		std::memcpy(words + raw.shape.send_piece() / 4, words, size);
		const thread_id flipper = spawn_thread(flips, "flips", B_NORMAL_PRIORITY, &f);
		(void)resume_thread(flipper);
		for (int i = 0; i < 30 && raw.state() == kOpen; i++) {
			SendSlot s{};
			s.kind = kSlotMessage;
			s.offset = raw.shape.send_piece();
			s.size = size;
			raw.slot(s);
			NEED(raw.until([&] { return raw.head() == raw.tail || raw.state() != kOpen; }, 200));
		}
		f.over = true;
		status_t status = B_OK;
		(void)wait_for_thread(flipper, &status);
	}
}
void fuzz_sender()
{
	std::mt19937 random(uint32(g_argument) * 1000 + 1);
	const Handle to(get_handle(1));
	change_while_read(to.get(), random);
	int closed = 0;
	for (int round = 0; round < kRounds; round++) {
		RawSender raw;
		if (raw.connect(to.get()) != kDone) {
			(void)snooze(3'000'000);
			continue;
		}
		const int steps = 1 + int(random() % 20);
		for (int i = 0; i < steps && raw.state() == kOpen; i++) {
			if (raw.tail - raw.head() > 3) {
				(void)snooze(1000);
			}
			const uint32 what = random() % 12;
			if (what < 6) {
				raw.message(fuzz_message(random), random() % 2 == 0 ? 0 : uint32(random()));
				// Written while it is read.
				auto* const arena = reinterpret_cast<uint32*>(raw.mine.at(raw.mine_at.arena));
				const uint32 at = uint32((raw.tail - 1) % 4) * raw.shape.send_piece() / 4;
				for (int k = int(random() % 200); k > 0; k--) {
					__atomic_store_n(&arena[at + random() % 100], uint32(random()) >> random() % 32,
					                 __ATOMIC_RELAXED);
				}
			} else if (what < 9) {
				SendSlot s{};
				s.kind = uint16(random() % 5);
				s.flags = uint16(random() % 3);
				s.value = random() % 4;
				s.offset = uint32(random() % 5000) * 8 % (random() % 2 == 0 ? 16384 : 100'000);
				s.size = uint32(random() % 600) * 8;
				s.deposit = random() % 3;
				s.address = random() % 3;
				raw.slot(s);
			} else if (what == 9) {
				Letter letter;
				for (uint32 k = random() % 5; k > 0; k--) {
					letter.add(random() % 2 == 0 ? random() % 4
					                             : uint64{random()} << 32 | random());
				}
				const Handle some(signal_create());
				for (uint32 k = random() % 4; k > 0; k--) {
					letter.add_cap(some.get());
				}
				(void)call(random() % 2 == 0 ? raw.badge.get() : to.get(), random() % 25, letter,
				           call_deadline(kForEver));
			} else if (what == 10) {
				raw.tail += random() % 100;
				World::store(raw.mine.at(kaos::ring::layout::tail), raw.tail,
				             kaos::sync::Order::release);
				ring(raw.bell);
			} else {
				World::store(raw.mine.at(raw.mine_at.consumer + kaos::ring::layout::head), random(),
				             kaos::sync::Order::release);
			}
		}
		closed += raw.state() == kOpen ? 0 : 1;
	}
	say("fuzz-sender: " + std::to_string(closed) + " connections were closed for it");
	const BMessenger honest = get(1); // it still works
	BMessage reply;
	SAME(honest.SendMessage(kSum, &reply), B_OK);
	SAME(reply.what, kSum);
	put_handle(3 + g_argument, to.get());
}

void fuzz_end()
{
	for (uint64 i = 0; i < g_argument; i++) {
		close_handle(get_handle(3 + i));
	}
	SAME(get(1).SendMessage(kEnd), B_OK);
}

// A receiver by hand: it takes connections, and then says anything.
void fuzz_receiver()
{
	std::mt19937 random(uint32(g_argument) * 1000 + 2);
	const RawEndpoint e;
	put_handle(1, e.badge(5));
	const Shape shape;
	const Region at(shape.reply_slots, shape.reply_arena);
	const Region s_at(shape.send_slots, shape.send_arena);
	struct Side {
		Handle region, signal, bell, theirs, badge;
		Mapping mine, s;
		uint64 tail = 0;
	};
	std::vector<std::unique_ptr<Side>> sides;
	for (;;) {
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_RECV, e.endpoint, now_ns() + 1'000'000, 0, 0, 0);
		if (r.status == KAOS_OK) {
			Letter in;
			in.receive(r.r2);
			if (kaos_meta_from_kernel(r.r2) != 0) {
				if (r.r3 == 5) {
					return;
				}
				continue;
			}
			Letter out;
			uint64 tag = random() % 8 == 0 ? random() % 40 : uint64{kDone};
			auto side = std::make_unique<Side>();
			Handle bell, badge, readable;
			if (r.r1 == kProbe) {
				out.add(1);
				out.add(77);
				out.add(9);
			} else if (r.r1 == kConnect && in.caps == 3) {
				SAME(make_memory(at.bytes, side->region, side->mine), B_OK);
				(void)kaos::ring::Producer<World>::format(side->mine.at(), at.producer, kSlotSize,
				                                          shape.reply_slots, kReplyFormat);
				(void)kaos::ring::Consumer<World>::format(side->mine.at(at.consumer),
				                                          Region::kConsumerPart);
				SAME(map_theirs(in.take(0).get(), s_at.bytes, side->s), B_OK);
				side->bell = in.take(1);
				side->theirs = in.take(2);
				side->signal = Handle(signal_create());
				SAME(make_bell(side->signal.get(), 1, bell), B_OK);
				badge = Handle(e.badge(100 + sides.size()));
				SAME(copy_with(side->region.get(), kReadOnlyGrant, readable), B_OK);
				out.add(9);
				out.add(1);
				out.add_cap(readable.get());
				out.add_cap(bell.get());
				out.add_cap(badge.get());
				tag = kDone;
			} else if (r.r1 == kJoin) {
				out.add(0);
				out.add(random() % 3);
			} else {
				for (uint32 k = random() % 6; k > 0; k--) {
					out.add(random() % 400);
				}
			}
			const uint64 meta = out.send();
			(void)kaos_syscall(KAOS_SYS_IPC_REPLY, r.r4, tag, meta, 0, 0, 0);
			if (side->mine) {
				sides.push_back(std::move(side));
			}
		}
		for (const auto& side : sides) {
			const auto tail_there =
			    World::load(side->s.at(kaos::ring::layout::tail), kaos::sync::Order::acquire);
			switch (random() % 10) {
			case 0:
			case 1:
			case 2:
			case 3: // as it should be
				World::store(side->mine.at(at.consumer + kaos::ring::layout::head), tail_there,
				             kaos::sync::Order::release);
				break;
			case 4:
			case 5: { // some answer
				ReplySlotWire slot{};
				slot.kind = uint16(random() % 3);
				slot.flags = uint16(random() % 4);
				slot.reply_id = random() % 60;
				slot.offset = random() % 600 * 8;
				slot.size = random() % 300 * 8;
				slot.held = random() % 3;
				auto* const arena = reinterpret_cast<uint32*>(side->mine.at(at.arena));
				for (int k = 0; k < 100; k++) {
					__atomic_store_n(&arena[random() % 1024], uint32(random()), __ATOMIC_RELAXED);
				}
				World::copy(
				    side->mine.at(KAOS_RING_OFF_SLOTS + side->tail % shape.reply_slots * kSlotSize),
				    &slot, sizeof slot);
				World::store(side->mine.at(kaos::ring::layout::tail), ++side->tail,
				             kaos::sync::Order::release);
				break;
			}
			case 6:
				if (random() % 20 == 0) {
					World::store(side->mine.at(at.state), random() % 5, kaos::sync::Order::release);
				}
				break;
			case 7:
				if (random() % 20 == 0) {
					World::store(side->mine.at(at.consumer + kaos::ring::layout::head), random(),
					             kaos::sync::Order::release);
				}
				break;
			default:
				break;
			}
			ring(side->bell);
		}
	}
}
std::atomic<int> g_sending;
status_t fuzz_sends(void* argument)
{
	const BMessenger to = *static_cast<const BMessenger*>(argument);
	std::mt19937 random(uint32(find_thread(nullptr)));
	for (int i = 0; i < 150; i++) {
		BMessage m = fuzz_message(random);
		if (random() % 10 == 0) {
			give(m, 6000, 2);
		}
		const bigtime_t from = system_time();
		if (random() % 2 == 0) {
			(void)to.SendMessage(&m, BMessenger(), 20'000);
		} else {
			BMessage reply;
			(void)to.SendMessage(&m, &reply, 20'000, 20'000);
		}
		NEED(system_time() - from < 20'000'000); // nobody hangs
	}
	g_sending--;
	return B_OK;
}
void fuzz_client()
{
	g_report = [](const char*) {};
	const BMessenger to = get(1);
	to.SetConnection(true);
	g_sending = 3;
	for (int i = 0; i < 3; i++) {
		(void)resume_thread(
		    spawn_thread(fuzz_sends, "sends", B_NORMAL_PRIORITY, const_cast<BMessenger*>(&to)));
	}
	while (g_sending != 0) {
		(void)snooze(10'000);
	}
}

// ---- conn.caps ----------------------------------------------------------------------------------

void caps_server()
{
	static Gate end; // the looper may still be in open() when this returns
	auto* const server = new Server([&](BMessage& m) {
		if (m.what == kGive) {
			check_given(m, m.GetInt32("size", 0), m.GetInt32("handles", 0));
			BMessage reply(kGive);
			(void)m.SendReply(&reply);
		} else {
			SAME(m.what, kEnd);
			end.open();
		}
	});
	put(1, BMessenger(server));
	end.wait();
	(void)snooze(1'000'000);
	if (const uint32 n = g_received_handles.load(); n != 0) {
		failed(__FILE__, __LINE__, "received handles that nobody has are counted", n);
	}
}
void caps_client()
{
	const BMessenger to = get(1);
	const Handle filled(get_handle(2)); // the other one has done its worst
	BMessage m(kGive);
	(void)m.AddInt32("handles", 1000);
	give(m, 0, 1000);
	BMessage reply;
	SAME(to.SendMessage(&m, &reply), B_OK);
	SAME(reply.what, kGive);
	SAME(to.SendMessage(kEnd), B_OK);
}
void caps_filler()
{
	const Handle to(get_handle(1));
	const Handle some(signal_create());
	{
		std::vector<std::unique_ptr<RawSender>> raws;
		uint32 given = 0;
		uint32 number = 1;
		int refused = 0;
		while (refused < 3) {
			if (raws.empty() || refused != 0 || given % 8184 == 0) {
				raws.push_back(std::make_unique<RawSender>());
				SAME(raws.back()->connect(to.get()), uint64{kDone});
			}
			for (bool more = true; more;) {
				Letter letter;
				letter.add(number++);
				for (int i = 0; i < 3; i++) {
					letter.add_cap(some.get());
				}
				const Called called = call(raws.back()->badge.get(), kDeposit, letter, kForEver);
				more = called.ok() && called.tag == kDone;
				given += more ? 3 : 0;
				if (given > kTeamHandles + 1000) {
					failed(__FILE__, __LINE__, "a team's table can be filled by others", given);
				}
				if (given % 8184 == 0) {
					break;
				}
				refused += more ? 0 : 1;
			}
		}
		say("deposited: " + std::to_string(given));
	}
	put_handle(2, some.get());
}

// ---- conn.capacity ------------------------------------------------------------------------------

void full_server()
{
	static Gate end; // the looper may still be in open() when this returns
	static Gate fills;
	static Gate holds;
	static Gate goes;
	bool first = true;
	int32 seen = 0;
	auto* const server = new Server([&](BMessage& m) {
		if (m.what == kHold) { // twice: the queue is filled between them
			if (first) {
				first = false;
				fills.wait();
			} else {
				holds.open();
				goes.wait();
			}
		} else if (m.what == kStep) {
			SAME(m.GetInt32("n", -1), seen);
			seen++;
		} else if (m.what == kCount) {
			BMessage reply(kCount);
			(void)reply.AddInt32("n", seen);
			(void)m.SendReply(&reply);
		} else {
			end.open();
		}
	});
	put(1, BMessenger(server));
	close_handle(get_handle(3)); // the ring is full
	fills.open();
	holds.wait();
	close_handle(get_handle(2)); // and again
	const int32 waiting = server->MessageQueue()->CountMessages();
	say("in the queue: " + std::to_string(waiting));
	if (waiting < 16 || waiting > (g_argument == 1 ? 17 : B_LOOPER_PORT_DEFAULT_CAPACITY)) {
		failed(__FILE__, __LINE__, "the queue has more than its capacity", waiting);
	}
	goes.open();
	end.wait();
}
void full_client()
{
	const BMessenger to = get(1);
	SAME(to.SendMessage(kHold), B_OK);
	SAME(to.SendMessage(kHold), B_OK);
	const auto bytes = pattern(g_argument == 1 ? 1 << 20 : 100);
	int32 n = 0;
	const auto send = [&](bigtime_t timeout) {
		BMessage m(kStep);
		(void)m.AddInt32("n", n);
		(void)m.AddData("bytes", B_RAW_TYPE, bytes.data(), ssize_t(bytes.size()));
		const status_t status = to.SendMessage(&m, BMessenger(), timeout);
		n += status == B_OK ? 1 : 0;
		return status;
	};
	const Handle any(signal_create());
	for (const uint64 key : {3, 2}) {
		status_t status = B_OK;
		while ((status = send(100'000)) == B_OK) {
			NEED(n < 1000);
		}
		SAME(status, B_TIMED_OUT);
		say("taken before it was full: " + std::to_string(n));
		NEED(n >= 32);
		if (key == 3) {
			put_handle(key, any.get());
		}
	}
	SAME(send(0), B_WOULD_BLOCK);
	const bigtime_t from = system_time();
	SAME(send(200'000), B_TIMED_OUT);
	NEED(system_time() - from >= 200'000);
	put_handle(2, any.get());
	SAME(send(B_INFINITE_TIMEOUT), B_OK); // it was woken
	BMessage reply;
	SAME(to.SendMessage(kCount, &reply), B_OK);
	SAME(reply.GetInt32("n", 0), n);
	SAME(to.SendMessage(kEnd), B_OK);
}

// ---- conn.limits, conn.memory -------------------------------------------------------------------

constexpr uint32 kMany = 500;

void many_server()
{
	static Gate end; // the looper may still be in open() when this returns
	auto* const server = new Server([&](BMessage& m) {
		if (m.what == kCount) {
			BMessage reply(kCount);
			(void)reply.AddInt64("frames", int64(frames_charged()));
			(void)m.SendReply(&reply);
		} else if (m.what == kEnd) {
			end.open();
		}
	});
	put(1, BMessenger(server));
	end.wait();
}
void many_client()
{
	const Handle to(get_handle(1));
	const BMessenger busy = get(1);
	busy.SetConnection(true);
	BMessage reply;
	const auto theirs = [&] {
		SAME(busy.SendMessage(kCount, &reply), B_OK);
		SAME(reply.what, kCount);
		return uint64(reply.GetInt64("frames", 0));
	};
	const uint64 mine = frames_charged();
	const uint64 before = mine + theirs();
	std::vector<std::unique_ptr<RawSender>> raws;
	const auto more = [&] {
		raws.push_back(std::make_unique<RawSender>());
		const uint64 tag = raws.back()->connect(to.get());
		if (tag != kDone) {
			raws.pop_back();
		}
		return tag;
	};
	while (raws.size() < kMany) {
		SAME(more(), uint64{kDone});
	}
	const uint64 own = frames_charged();
	const uint64 kib = (own + theirs() - before) * 4;
	say("500 connections: " + std::to_string(kib) + " KiB, here " +
	    std::to_string((own - mine) * 4));
	NEED(kib < uint64{16} << 10);
	if (g_argument == 0) {
		SAME(busy.SendMessage(kEnd), B_OK);
		return;
	}
	uint64 tag = kDone;
	while (tag == kDone && raws.size() < size_t{2} * kConnectionsHard) {
		tag = more();
	}
	SAME(tag, uint64{kLimit});
	SAME(raws.size(), size_t{kConnectionsHard - 1}); // and the busy one
	(void)theirs();
	(void)snooze(3'000'000); // now they were silent for long
	(void)theirs();
	const auto closed = [&] {
		return std::ranges::count_if(raws, [](const auto& r) { return r->state() == kClosed; });
	};
	SAME(closed(), 0);
	raws.pop_back(); // one goes by itself, and lets another in, for whom the oldest has to go
	(void)snooze(100'000);
	SAME(more(), uint64{kDone});
	(void)theirs();
	(void)snooze(10'000);
	SAME(closed(), 1);
	NEED(raws[0]->state() == kClosed);
	raws[5]->message(BMessage(kStep), 0); // the others work
	NEED(raws[5]->until([&] { return raws[5]->head() == 1; }));
	SAME(busy.SendMessage(kEnd), B_OK);
}

// ---- Grants, messengers -------------------------------------------------------------------------

constexpr uint32 kHello = 'helo', kTry = 'try ', kTried = 'trid', kKeep = 'keep', kSwap = 'swap';
constexpr uint32 kCommands[] = {B_GET_PROPERTY,
                                B_SET_PROPERTY,
                                B_COUNT_PROPERTIES,
                                B_CREATE_PROPERTY,
                                B_DELETE_PROPERTY,
                                B_EXECUTE_PROPERTY,
                                B_GET_SUPPORTED_SUITES,
                                B_CUT,
                                B_COPY,
                                B_PASTE,
                                B_SELECT_ALL,
                                B_UNDO,
                                B_REDO,
                                B_KEY_DOWN,
                                B_QUIT_REQUESTED,
                                _QUIT_,
                                B_PULSE,
                                B_WINDOW_ACTIVATED};
constexpr uint32 kMessages[] = {B_REFS_RECEIVED, '_OBS', '_OBE', B_SIMPLE_DATA, 'abcd', B_REPLY};

void grant_server()
{
	static Gate end; // the looper may still be in open() when this returns
	BHandler* other = nullptr;
	BHandler* told = nullptr;
	std::atomic<int32> gone = 0;
	Server* server = nullptr;
	server = new Server([&](BMessage& m) {
		BMessage reply(m.what);
		switch (m.what) {
		case kHello:
			NEED(m.GetInt32("token", 0) != 0);
			SAME(m.SendReply(&reply), B_OK);
			break;
		case kTry: { // what lets its return address through?
			const BMessenger back = m.ReturnAddress();
			NEED(back.IsValid() && !back.IsTargetLocal());
			BMessenger script;
			SAME(m.FindMessenger("script", &script), B_OK);
			for (const bool may : {false, true}) {
				for (const uint32 what : kCommands) {
					BMessage answer;
					if (what == _QUIT_ || what == B_QUIT_REQUESTED) {
						continue;
					}
					SAME((may ? script : back).SendMessage(what, &answer), B_OK);
					const bool refused = answer.what == B_MESSAGE_NOT_UNDERSTOOD &&
					                     answer.GetInt32("error", 0) == B_NOT_ALLOWED;
					if (refused == may) {
						failed(__FILE__, __LINE__,
						       "a command by a return address, or none by a grant",
						       (long long)what);
					}
				}
			}
			for (const uint32 what : kMessages) {
				BMessage answer;
				SAME(back.SendMessage(what, &answer), B_OK);
				SAME(answer.what, kTried);
			}
			BMessage specified('abcd');
			BMessage none;
			(void)specified.AddMessage("specifiers", &none);
			BMessage answer;
			SAME(back.SendMessage(&specified, &answer), B_OK);
			SAME(answer.what, uint32{B_MESSAGE_NOT_UNDERSTOOD});
			SAME(m.SendReply(&reply), B_OK);
			break;
		}
		case kKeep: // a badge for each
			(void)reply.AddMessenger("to", m.GetBool("tell", false) ? messenger_for(told, 7, true)
			                                                        : BMessenger(other));
			SAME(m.SendReply(&reply), B_OK);
			break;
		case kSwap: { // theirs twice, and ours
			BMessenger a, b, own;
			SAME(m.FindMessenger("a", &a), B_OK);
			SAME(m.FindMessenger("b", &b), B_OK);
			SAME(m.FindMessenger("own", &own), B_OK);
			NEED(a == b && a.HashValue() == b.HashValue() && !(a == own));
			NEED(a == m.ReturnAddress());
			NEED(own.IsTargetLocal() && own == BMessenger(server));
			SAME(m.SendReply(&reply), B_OK);
			break;
		}
		case kEnd:
			end.open();
			break;
		default:
			NEED(false);
		}
	});
	other = server->with(
	    [](BMessage& m) { failed(__FILE__, __LINE__, "the message chose its handler", m.what); });
	told = server->with([&](BMessage& m) {
		SAME(m.what, kGrantGone);
		SAME(m.GetInt64("cookie", 0), 7);
		gone++;
	});
	{
		kaos_handle_t badge = 0; // the one that the test keeps is a copy of it
		SAME(mint(BMessenger(server), &badge), B_OK);
		put_handle(1, badge);
		close_handle(badge);
	}
	(void)other->Looper();
	end.wait();
	(void)snooze(2'000'000);
	if (const uint32 left = count_grants(); left != 0) {
		failed(__FILE__, __LINE__, "grants are left", left);
	}
	SAME(gone.load(), 1);
}
void grant_client()
{
	const BMessenger to = get(1);
	forget(1);
	BMessage reply;
	for (int32 token = 1; token < 12; token++) {
		BMessage m(kHello);
		(void)m.AddInt32("token", token);
		SAME(to.SendMessage(&m, &reply), B_OK);
		SAME(reply.what, kHello);
	}
	auto* const mine = new Server([](BMessage& m) {
		BMessage tried(kTried);
		(void)m.SendReply(&tried);
	});
	// Asked by the server, who waits for this looper meanwhile.
	auto* const asker = new Server([](BMessage&) {}, "asker");
	const BMessenger local(mine);
	for (const uint32 what : {uint32{B_GET_PROPERTY}, uint32{B_KEY_DOWN}, uint32{B_COPY}}) {
		SAME(local.SendMessage(what, &reply), B_OK); // within the team everything goes
		SAME(reply.what, kTried);
	}
	static Gate over; // the looper may still be in open() when this returns
	auto* const waits = new Server(
	    [&](BMessage& m) {
		    SAME(m.what, kTry);
		    over.open();
	    },
	    "waits");
	(void)waits;
	(void)asker;
	BMessage m(kTry);
	(void)m.AddMessenger("script", local.ForScripting());
	SAME(to.SendMessage(&m, local), B_OK);
	BMessage swap(kSwap);
	(void)swap.AddMessenger("a", local);
	(void)swap.AddMessenger("b", BMessenger(mine));
	(void)swap.AddMessenger("own", to);
	SAME(to.SendMessage(&swap, local), B_OK);
	for (int i = 0; i < 300; i++) {
		BMessage keep(kKeep);
		(void)keep.AddBool("tell", i % 100 == 0 || i % 100 == 1);
		SAME(to.SendMessage(&keep, &reply), B_OK);
		BMessenger got;
		SAME(reply.FindMessenger("to", &got), B_OK);
		NEED(got.IsValid());
		static BMessenger s_last;
		if (i % 100 == 0) {
			s_last = got; // so that the grant is there until the end
		}
	}
	SAME(to.SendMessage(kEnd), B_OK);
}

// ---- script.allowed (LLD-04.5 §4.4)
// --------------------------------------------------------------

constexpr uint32 kYours = 'your', kMine = 'mine';

template <class... How> BMessage script(uint32 what, How... how)
{
	BMessage m(what);
	(how(m), ...);
	return m;
}
// "InternalName of Handler `index`" is what it is asked.
BMessage name_of(int32 index)
{
	return script(B_GET_PROPERTY, [=](BMessage& m) {
		(void)m.AddSpecifier("InternalName");
		(void)m.AddSpecifier("Handler", index);
	});
}
BMessage property(const char* name)
{
	return script(B_GET_PROPERTY, [=](BMessage& m) { (void)m.AddSpecifier(name); });
}
bool answered(const BMessenger& to, BMessage message, BMessage& reply)
{
	SAME(to.SendMessage(&message, &reply), B_OK);
	const bool ok = reply.what == B_REPLY;
	if (!ok) {
		SAME(reply.what, uint32{B_MESSAGE_NOT_UNDERSTOOD});
		SAME(reply.GetInt32("error", 0), B_NOT_ALLOWED);
	}
	return ok;
}

class Scripted final : public BLooper
{
  public:
	explicit Scripted(const char* name) : BLooper(name)
	{
		AddHandler(new BHandler("inner"));
		(void)Run();
	}
	void MessageReceived(BMessage* message) override
	{
		if (message->what == kMine) { // the asker's own, that it got from itself by a script
			BMessenger theirs;
			SAME(message->FindMessenger("messenger", &theirs), B_OK);
			BMessage reply;
			const bool may = answered(theirs, property("InternalName"), reply);
			if (may != message->GetBool("may", false)) {
				failed(__FILE__, __LINE__, "a messenger lets more through than it was given", may);
			}
			(void)message->SendReply(kMine);
		} else {
			BLooper::MessageReceived(message);
		}
	}
};

void script_server()
{
	static Gate end; // the looper may still be in open() when this returns
	auto* const scripted = new Scripted("scripted");
	put(1, BMessenger(scripted));
	put(2, BMessenger(scripted).ForScripting());
	auto* const ends = new Server([](BMessage&) { end.open(); });
	put(3, BMessenger(ends));
	end.wait();
}
void script_client()
{
	const BMessenger plain = get(1);
	const BMessenger may = get(2);
	BMessage reply;
	// By what everybody gets: nothing that is a script.
	NEED(!answered(plain, name_of(1), reply));
	NEED(!answered(plain, property("Handlers"), reply));
	NEED(!answered(plain, script(B_GET_SUPPORTED_SUITES), reply));
	NEED(!answered(plain, script(kYours, [](BMessage& m) { (void)m.AddSpecifier("Any"); }), reply));
	// By the registrar's: all of it, and by what the answers give.
	NEED(answered(may, name_of(1), reply));
	NEED(std::strcmp(reply.GetString("result", ""), "inner") == 0);
	NEED(answered(may, script(B_GET_SUPPORTED_SUITES), reply) && reply.HasString("suites", 1));
	NEED(answered(may, property("Handlers"), reply));
	const BMessage handlers = reply;
	for (int32 i = 0; i < 2; i++) {
		BMessenger one;
		SAME(handlers.FindMessenger("result", i, &one), B_OK);
		NEED(answered(one, property("InternalName"), reply));
		NEED(std::strcmp(reply.GetString("result", ""), i == 0 ? "scripted" : "inner") == 0);
		NEED(answered(one, property("Messenger"), reply));
		BMessenger again;
		SAME(reply.FindMessenger("result", &again), B_OK);
		NEED(again == one && answered(again, property("InternalName"), reply));
	}
	// What this team's own scripts give out is for this team.
	auto* const own = new Scripted("own");
	for (const bool lets : {false, true}) {
		NEED(answered(BMessenger(own), property("Messenger"), reply));
		BMessenger got;
		SAME(reply.FindMessenger("result", &got), B_OK);
		NEED(got.IsTargetLocal());
		BMessage mine(kMine);
		(void)mine.AddMessenger("messenger", lets ? got.ForScripting() : got);
		(void)mine.AddBool("may", lets);
		SAME(plain.SendMessage(&mine, &reply), B_OK);
		SAME(reply.what, kMine);
	}
	SAME(get(3).SendMessage(kEnd), B_OK);
}

// ---- conn.ask, after a death --------------------------------------------------------------------

void death_server() // dies, or its looper quits, with questions in its hands
{
	std::vector<BMessage*> held;
	Server* server = nullptr;
	static Gate end; // the looper may still be in open() when this returns
	server = new Server([&](BMessage& m) {
		if (m.what == kKeep) {
			held.push_back(server->DetachCurrentMessage());
		} else if (g_argument == 2) { // an answer, and the end
			BMessage reply(kSum);
			(void)m.SendReply(&reply);
			end_team(0);
		} else if (g_argument == 0) {
			end_team(0);
		} else if (g_argument == 1) {
			end.open();
			server->Quit();
		}
	});
	put(1, BMessenger(server));
	end.wait();
	for (BMessage* const m : held) {
		delete m; // nobody will answer it now
	}
	(void)get_handle(2);
}
std::atomic<int> g_asked;
status_t asks(void* argument)
{
	const BMessenger to = *static_cast<const BMessenger*>(argument);
	BMessage reply;
	SAME(to.SendMessage(kKeep, &reply), B_OK);
	SAME(reply.what, uint32{B_NO_REPLY});
	g_asked--;
	return B_OK;
}
void death_client()
{
	const BMessenger to = get(1);
	to.SetConnection(g_argument % 2 != 0);
	g_asked = 3;
	for (int i = 0; i < 3; i++) {
		(void)resume_thread(
		    spawn_thread(asks, "asks", B_NORMAL_PRIORITY, const_cast<BMessenger*>(&to)));
	}
	(void)snooze(100'000);
	if (g_argument >= 2) {
		BMessage reply;
		SAME(to.SendMessage(kDie, &reply), B_OK);
		SAME(reply.what, kSum);
	} else {
		// Nobody waits for what it does: it may have ended before its team said that it has it.
		if (const status_t s = to.SendMessage(kDie); s != B_BAD_PORT_ID) {
			SAME(s, B_OK);
		}
	}
	for (int i = 0; i < 1000 && g_asked != 0; i++) {
		(void)snooze(10'000);
	}
	if (g_asked != 0) {
		failed(__FILE__, __LINE__, "who asked a team that has gone still waits", g_asked);
	}
	SAME(to.SendMessage(kSum), B_BAD_PORT_ID);
	const Handle any(signal_create());
	put_handle(2, any.get());
}

} // namespace

int team_main(const uint64* words)
{
	g_test = words[0];
	g_argument = words[2];
	switch (words[1]) {
	case kAskServer:
		ask_server();
		break;
	case kAskClient:
		ask_client();
		break;
	case kOrderServer:
		order_server();
		break;
	case kOrderClient:
		order_client();
		break;
	case kWordsServer:
		words_server();
		break;
	case kWordsClient:
		words_client();
		break;
	case kHung:
		hung();
		break;
	case kHungClient:
		hung_client();
		break;
	case kQuickServer:
		quick_server();
		break;
	case kDeafAsker:
		deaf_asker();
		break;
	case kFuzzServer:
		fuzz_server();
		break;
	case kFuzzSender:
		fuzz_sender();
		break;
	case kFuzzEnd:
		fuzz_end();
		break;
	case kFuzzReceiver:
		fuzz_receiver();
		break;
	case kFuzzClient:
		fuzz_client();
		break;
	case kCapsServer:
		caps_server();
		break;
	case kCapsClient:
		caps_client();
		break;
	case kCapsFiller:
		caps_filler();
		break;
	case kFullServer:
		full_server();
		break;
	case kFullClient:
		full_client();
		break;
	case kManyServer:
		many_server();
		break;
	case kManyClient:
		many_client();
		break;
	case kGrantServer:
		grant_server();
		break;
	case kGrantClient:
		grant_client();
		break;
	case kScriptServer:
		script_server();
		break;
	case kScriptClient:
		script_client();
		break;
	case kDeathServer:
		death_server();
		break;
	case kDeathClient:
		death_client();
		break;
	default:
		NEED(false);
	}
	return 0;
}
