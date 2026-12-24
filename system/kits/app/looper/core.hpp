// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Loopers as libbe has them behind its classes (LLD-04.3 §3). Locks, outermost first: a looper's;
// the wait table's; a part of the address or token table; the grants'; the runners'; a queue's.
// Under all but the first, no code of the program runs.
#pragma once

#include "../message/message_data.hpp"
#include "../private/kaos/messenger.h"
#include "sleeping.hpp"
#include "system.hpp"
#include "wait_table.hpp"

#include <Locker.h>
#include <Message.h>
#include <Messenger.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

class BHandler;
class BLooper;
class BMessageFilter;
class BMessageQueue;

namespace BPrivate {

inline constexpr uint32 kPreferredToken = 0xFFFFFFFE;
inline constexpr uint64 kLocalBit = uint64{1} << 63;
inline constexpr uint64 kControlBit = uint64{1} << 62;
inline constexpr uint32 kSourceBits = 62;
inline constexpr uint32 kDrainMax = 64;
inline constexpr bigtime_t kGiveWay = 1000;

// The controls of the tests (LLD-04.3 §8). Each is one mistake.
struct LooperFlaws {
	bool local_bound = false;   // posts of the team count against the capacity
	bool gone_late = false;     // the lock is let go of before the looper is known to be gone
	bool keeps_waiting = false; // a detached request still counts as the looper's
	bool all_edges = false;     // a lock with a time limit makes an order too
	bool arm_all = false;       // every source is armed before each sleep
	bool no_way = false;        // the looper does not let others have its lock
	bool debt_copied = false;   // a copy takes the debt
	bool untagged = false;      // a runner does not know what is still queued
	bool copy_sent_on = false;  // a script for another looper is copied
	bool no_limit = false;      // two handlers may name each other for ever
	bool script_always = false; // each messenger in an answer can be scripted
};
#ifdef KAOS_BE_FLAW_LOOPER
inline constexpr LooperFlaws kLooperFlaws{.KAOS_BE_FLAW_LOOPER = true};
#else
inline constexpr LooperFlaws kLooperFlaws{};
#endif

class BenaphoreGuard
{
  public:
	explicit BenaphoreGuard(benaphore& lock) : lock_(lock) { benaphore_lock(&lock_); }
	~BenaphoreGuard() { benaphore_unlock(&lock_); }
	BenaphoreGuard(const BenaphoreGuard&) = delete;
	BenaphoreGuard& operator=(const BenaphoreGuard&) = delete;

  private:
	benaphore& lock_;
};

// ---- Answers ------------------------------------------------------------------------------------

// Where a thread waits for an answer (§3.4). A thread has one, and a message can outlive the
// thread.
struct ReplySlot final : Counted {
	~ReplySlot() override;
	uint32 word = 0; // serial << 3 | SlotState; slept on
	BMessage* reply = nullptr;
};

// Who gets the answer that a message owes. Exactly one answer() is called, or it is deleted.
class ReplyPath
{
  public:
	ReplyPath() = default;
	ReplyPath(const ReplyPath&) = delete;
	ReplyPath& operator=(const ReplyPath&) = delete;
	virtual ~ReplyPath();
	virtual status_t answer(BMessage&& reply) = 0;
	virtual void let_out() {} // the looper has let the request out of its hands
};

// Says whether a runner's last message still waits in a queue of this team (§4.9).
struct RunnerTag final : Counted {
	~RunnerTag() override;
	std::atomic<bool> queued = false;
};

class Target;

// Where a message came from (§3.2). Without one it was never sent. A message that is deleted with
// a debt pays with B_NO_REPLY.
struct Delivered final : Delivery {
	~Delivered() override;
	std::unique_ptr<Delivery> copy() const override; // without the debt

	uint32 token = kPreferredToken;
	uint32 grant = 0;
	uint64 cookie = 0;
	Origin origin = Origin::none;
	bool is_reply = false;
	bool was_waited_for = false; // so a second answer is one too many
	bool by_script = false;      // by a grant that lets commands through
	bool counted = false;        // against the queue's capacity
	uint32 bytes = 0;            // so many of them
	bool dropped = false;
	std::unique_ptr<ReplyPath> debt;
	Ref<Target> back;
	Ref<RunnerTag> tag;
	std::unique_ptr<BMessage> previous;
};
Delivered* delivery_of(const BMessage& message); // or null
Delivered& make_delivery(BMessage& message);     // throws std::bad_alloc

// ---- A queue ------------------------------------------------------------------------------------

// Linked through the messages. Its lock is one that nests, since a program may hold it too
// (BMessageQueue::Lock()).
class Queue
{
  public:
	~Queue() { clear(); }

	// B_BAD_PORT_ID: it is closed. The queue has the message only if the answer is B_OK. `taken`:
	// from a ring, when there was room; it cannot go back.
	status_t append(BMessage* message, bool taken = false);
	bool room() const;              // for another message from another team
	BMessage* take();               // the first; for the looper
	bool remove(BMessage* message); // for the program, which can answer it anywhere
	BMessage* at(int32 index) const;
	BMessage* find(uint32 what, int32 index) const;
	void close(); // no more messages
	void clear(); // outside its lock, since each may send an answer

	mutable BLocker lock;
	uint32 count = 0;
	uint32 remote = 0;        // of them, against the capacity
	uint64 remote_bytes = 0;  // and theirs
	uint32 capacity = 0;      // 0: no limit, nobody is told
	uint32 asleep = 0;        // the looper sleeps, or is about to
	kaos_handle_t signal = 0; // to wake it with
	const char* name = "";
	bool of_program = false; // its BMessageQueue deletes it

  private:
	void unlink(BMessage* before, BMessage* message);

	BMessage* head_ = nullptr;
	BMessage* tail_ = nullptr;
	bool closed_ = false;
	uint32 told_ = 0;
};

// ---- Sources ------------------------------------------------------------------------------------

// Anything but local posts: a connection from another team, the app_server's ring, a port's ring
// (§4.4, §5.2). Used by the looper's thread only.
class Source
{
  public:
	enum class Got : uint8 { message, empty, closed };

	Source() = default;
	Source(const Source&) = delete;
	Source& operator=(const Source&) = delete;
	virtual ~Source();
	virtual Got take(BMessage*& message) = 0; // checked, with its delivery
	virtual bool arm() = 0;                   // true: it will raise its bit; false: look again
	virtual void disarm() = 0;
	virtual void close() = 0;
	// When it last had something, if it can be taken back from who does not use it (LLD-04.2 §4.9).
	virtual bigtime_t quiet_since() const { return B_INFINITE_TIMEOUT; }
	virtual bool take_back() { return false; } // true: nothing was lost, and close() is next

	static constexpr uint8 kNoBit = 0xFF;
	uint8 bit = kNoBit; // the looper's to give, if it has none from next_bit
	bool active = true;
};

#ifdef KAOS_BE_COUNTS // the tests' count of sources that a looper looked at
extern std::atomic<uint64> g_sources_looked;
#endif

class Sources
{
  public:
	void add(std::unique_ptr<Source> source);
	void remove(Source* source);
	void gone(Source* source); // its peer died: what it sent is still taken
	void rang(uint64 bits);
	bool active() const { return !active_.empty(); }
	size_t size() const { return all_.size(); }
	// Closes the one that was silent for longest, if that is since before `before`.
	bool take_one_back(bigtime_t before);
	// The next one's next message, or null.
	void take_one(BMessage*& message);
	void arm_again(); // a control: every one, before each sleep
	void close_all();

  private:
	void deactivate(size_t at);

	std::vector<std::unique_ptr<Source>> all_;
	std::vector<Source*> active_;
	std::vector<Source*> by_bit_[kSourceBits];
	size_t next_ = 0;
	uint32 given_ = 0;
};

// ---- A looper's core ----------------------------------------------------------------------------

// The looper's lock. It is not fair, but tells its own looper when somebody was waiting for it, and
// when that one has had it (§4.6, LLD-04.4 §4.2).
struct FairLock {
	benaphore state = BENAPHORE_INITIALIZER;
	uint32 waiters = 0;
	uint32 passed = 0;
	uint32 looper_waits = 0;

	bool try_lock();
	bool lock(Deadline deadline, bigtime_t timeout); // the two say the same
	void unlock() { benaphore_unlock(&state); }
};

// What outlives the BLooper: messengers, messages and threads that wait for its lock hold it.
struct LooperCore final : Counted {
	LooperCore(BLooper* of, const char* name, int32 capacity);
	~LooperCore() override;

	// B_BAD_VALUE: the looper is gone. `caller`: for the report of an order of locks that is wrong.
	status_t lock(bigtime_t timeout, const void* caller);
	void unlock();
	bool locked_by_me() const;
	int32 unlock_fully(); // how often it was locked
	status_t post(std::unique_ptr<BMessage> message);

	const uint64 serial;
	uint32 token = 0;                    // the looper's own, as a handler
	std::atomic<uint32> connections = 0; // from other teams
	std::atomic<uint32> next_bit = 0;    // for a bell that is made before the looper has its source
	std::atomic<BLooper*> looper;        // null: gone. Changes under the lock.
	char name[B_OS_NAME_LENGTH] = {};
	FairLock fair;
	WaitLooper wait; // owner and thread
	int32 nesting = 0;
	int32 requests = 0; // the owner, and who waits
	uint32 ended = 0;   // slept on
	kaos_handle_t signal;
	Queue queue;

	// Under the queue's lock, from any thread.
	std::vector<std::unique_ptr<Source>> new_sources;
	std::vector<Source*> gone_sources;
};

status_t looper_add_source(LooperCore& core, std::unique_ptr<Source> source);
void looper_source_gone(LooperCore& core, Source* source);

Ref<LooperCore> core_of(const BLooper* looper); // null: there is no looper at this address
void enlist(LooperCore& core);
void delist(BLooper* looper);
int32 count_loopers();
std::vector<Ref<LooperCore>> all_loopers(); // in the order in which they were made
BLooper* looper_at(int32 index);
BLooper* looper_of(thread_id thread);

// Waits until the looper's thread has ended (§4.11).
void wait_for_end(LooperCore& core);

// ---- Tokens -------------------------------------------------------------------------------------

uint32 new_token(BHandler* handler);
void set_token_looper(uint32 token, LooperCore* core);
void drop_token(uint32 token);
BHandler* handler_of(uint32 token, const LooperCore& core); // null: gone, or in another looper
uint32 token_of(const BHandler& handler);

// ---- Targets ------------------------------------------------------------------------------------

struct SendOptions {
	Ref<Target> back; // the return address
	std::unique_ptr<BMessage> previous;
	bool is_reply = false;
	bigtime_t timeout = B_INFINITE_TIMEOUT; // for another team
	Ref<RunnerTag> tag;
};

// What a messenger that leaves the team lets through (§4.2, §4.10).
enum GrantFlags : uint32 {
	kScript = 1 << 0, // commands too
	kTell = 1 << 1,   // the looper hears of its end
};

// What a BMessenger points to. It never changes.
class Target : public Cap
{
  public:
	~Target() override;
	virtual bool local() const = 0;
	virtual bool valid() const = 0;
	virtual team_id team() const = 0;
	virtual bool same(const Target& other) const = 0;
	virtual uint32 hash() const = 0;
	virtual void set_connection(bool) {}
	virtual status_t send(const BMessage& message, SendOptions&& options) = 0;
	virtual status_t ask(const BMessage& message, SendOptions&& options, BMessage& reply,
	                     bigtime_t answer_timeout) = 0;
};

class LocalTarget final : public Target
{
  public:
	LocalTarget(Ref<LooperCore> core, uint32 token, uint64 cookie = 0, uint32 flags = 0)
	    : core_(std::move(core)), token_(token), flags_(flags), cookie_(cookie)
	{
	}
	// The same handler, for somebody else.
	Ref<Target> with(uint64 cookie, uint32 flags) const
	{
		return Ref<Target>::adopt(new LocalTarget(core_, token_, cookie, flags));
	}
	uint64 cookie() const { return cookie_; }
	uint32 flags() const { return flags_; }
	void revoke() const; // every badge that left with this one's grant

	LooperCore& core() const { return *core_; }
	uint32 token() const { return token_; }
	BHandler* handler() const; // null: gone, or the preferred one

	bool local() const override { return true; }
	bool valid() const override;
	team_id team() const override;
	bool same(const Target& other) const override;
	uint32 hash() const override;
	status_t send(const BMessage& message, SendOptions&& options) override;
	status_t ask(const BMessage& message, SendOptions&& options, BMessage& reply,
	             bigtime_t answer_timeout) override;
	status_t handle_to_send(kaos_handle_t& handle, bool& made) const override;

  private:
	Ref<LooperCore> core_;
	uint32 token_;
	uint32 flags_; // of its grant, once it leaves the team
	uint64 cookie_;
};

// ---- What the transport does for them (LLD-04.2) ------------------------------------------------

// A badge for one handler, and the end of all, or of one kind. The looper's lock is not needed.
status_t grant_badge(LooperCore& core, uint32 token, uint64 cookie, uint32 flags,
                     kaos_handle_t& badge);
void revoke_grants(LooperCore& core, uint32 token, uint64 cookie, uint32 flags, bool all_of_it);
// The target behind a capability that came with a message; null: it is none.
Ref<Target> target_over(Ref<Cap> cap);

// Libbe's own way into a BMessenger.
struct MessengerAccess {
	static Ref<Target> target(const BMessenger& messenger);
	static BMessenger messenger(Ref<Target> target);
};

// ---- Waiting ------------------------------------------------------------------------------------

struct KitWorld {
	using Order = kaos::sync::Order;
	static uint64_t load(const uint64_t* p, Order) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
	static uint32_t load32(const uint32_t* p, Order)
	{
		return __atomic_load_n(p, __ATOMIC_ACQUIRE);
	}
	static void store32(uint32_t* p, uint32_t v, Order)
	{
		__atomic_store_n(p, v, __ATOMIC_RELEASE);
	}
	static bool cas32(uint32_t* p, uint32_t expect, uint32_t want, Order)
	{
		return __atomic_compare_exchange_n(p, &expect, want, false, __ATOMIC_ACQ_REL,
		                                   __ATOMIC_ACQUIRE);
	}
	static void lock(uint64_t* p) { benaphore_lock(reinterpret_cast<benaphore*>(p)); }
	static void unlock(uint64_t* p) { benaphore_unlock(reinterpret_cast<benaphore*>(p)); }
	static void wake(const uint32_t* p) { word_wake_all(p); }
};

// Leaves a record for the time that it lives, and acts on a cycle that it closes.
class Waiting
{
  public:
	Waiting(WaitKind kind, LooperCore& on, bool forever, uint32* slot = nullptr, uint32 word = 0);
	~Waiting();
	Waiting(const Waiting&) = delete;
	Waiting& operator=(const Waiting&) = delete;

  private:
	WaitRecord record_;
};

// This thread's slot, for one wait. `deliver` sends the request with the path for its answer.
class Asking
{
  public:
	Asking();
	std::unique_ptr<ReplyPath> path() const;
	// Of a looper of this team, or null.
	status_t wait(LooperCore* of, bigtime_t timeout, BMessage& reply);
	void give_up(); // nothing was sent

  private:
	Ref<ReplySlot> slot_;
	uint32 waiting_;
};

// ---- Orders of locks, in debug builds (§4.8) ----------------------------------------------------

#ifdef KAOS_BE_DEBUG
inline constexpr bool kDebug = true;
#else
inline constexpr bool kDebug = false;
#endif
void order_locked(const LooperCore& core, bool forever, const void* caller);
void order_unlocked(const LooperCore& core);
void order_gone(const LooperCore& core);
void order_sync_send(const LooperCore& to);

} // namespace BPrivate
