// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The sending side of a connection (LLD-04.2 §4.4, §4.5, §4.7 to §4.9). Each thread of the team may
// send on it, and wait there.
#pragma once

#include "line.hpp"
#include "team.hpp"

#include <kaos/ring/user_world.hpp>
#include <unordered_map>

namespace BPrivate {

// It is closed, and the message was not taken: another way must be found.
inline constexpr status_t kAnotherWay = B_INTERRUPTED;

// One message, and how long everything may take.
struct Sending {
	const BMessage& message;
	uint32 flags = 0; // of the header
	Ref<Target> back;
	Deadline until = kForEver; // for the delivery
	bool asks = false;         // the rest is for a question
	Deadline answer_until = kForEver;
	BMessage* reply = nullptr;
	Ref<Target> asked;
};
// What came as an answer, or that none will. B_OK, or what is wrong with it.
status_t take_answer(const Ref<FlatBuffer>& bytes, const Ref<CapSet>& caps, const Sending& s);
status_t take_no_answer(const Sending& s);
status_t fetch_all(kaos_handle_t from, uint32 number, CapSet& caps);
status_t bytes_of(Ref<CapSet>& caps, uint32 size, Ref<FlatBuffer>& bytes); // of the first, a Memory

class Outgoing final : public Record
{
  public:
	Outgoing();
	~Outgoing() override;
	// `badge` is one for the looper. The looper's number, and this badge's route.
	status_t open(kaos_handle_t badge, uint64 value, uint64& looper);

	// `value`: of the messenger's badge. kAnotherWay: nothing was sent.
	status_t send(kaos_handle_t badge, uint64 value, Sending& s);
	void end_route(uint64 value); // the last messenger with this badge has gone
	bool ended() const
	{
		return ended_.load(std::memory_order_acquire) || peer_gone_.load(std::memory_order_acquire);
	}
	bool close_if_idle(bigtime_t now); // the dispatcher's

	void gone() override; // the dispatcher's: the receiver closed its side, or died

	// ---- For Line ----
	void lock() { benaphore_lock(&lock_); }
	void unlock() { benaphore_unlock(&lock_); }
	bool try_lock() { return benaphore_lock_etc(&lock_, B_RELATIVE_TIMEOUT, 0) == B_OK; }
	bool sleep(Deadline until) { return signal_wait(signal_.get(), until) != 0; }
	bool wait(const uint32& word, uint32 seen, Deadline until)
	{
		return word_wait(&word, seen, until);
	}
	void wake(const uint32& word) { word_wake_all(&word); }
	bool dead();
	void answers();
	bool fits(const Waiter& w);
	bool prepare(bool space);
	bool prepare_space();
	void unprepare();

  private:
	using World = kaos::ring::UserWorld;
	struct Address {
		Ref<Target> target;
		uint32 number;
		uint64 used;
	};
	struct Prepared { // a message that is not written into the ring directly
		FlatOut flat;
		Handle memory; // large
		Mapping mapping;
		uint32 deposit = 0;
	};

	status_t need_route(kaos_handle_t badge, uint64 value, uint32& route, Deadline until);
	status_t need_address(const Ref<Target>& back, uint32& number, Deadline until);
	status_t prepare(const Sending& s, const FlatPlan& plan, Prepared& p);
	status_t put_down(uint32 number, const std::vector<kaos_handle_t>& handles, Deadline until);
	void drop_deposit(uint32 number);
	static uint32 next_number(uint32& counter);
	// Under the lock.
	status_t publish(SendSlot& slot, uint32 bytes);
	void flush();
	void pend(SendKind kind, uint32 number);
	void end();
	status_t wait_for_answer(Sending& s, uint32 id);

	const Shape shape_;
	const Region mine_at_, theirs_at_;
	Mapping mine_, theirs_;
	Handle signal_, bell_, badge_;
	std::atomic<bool> ended_ = false;
	std::atomic<bool> peer_gone_ = false; // its last answers may still be in the ring

	benaphore lock_ = BENAPHORE_INITIALIZER;
	std::optional<kaos::ring::Producer<World>> send_;
	std::optional<kaos::ring::Consumer<World>> replies_;
	Arena arena_;
	uint64 published_ = 0;
	uint32 outstanding_ = 0;
	uint32 questions_ = 0;
	uint32 deposits_ = 0;
	struct Route {
		uint32 number = 0;
		uint64 used = 0;
	};
	std::unordered_map<uint64, Route> routes_; // by the badge's value
	std::vector<Address> addresses_;
	uint64 uses_ = 0;
	std::vector<SendSlot> pending_; // ends of routes and addresses that did not fit
	std::vector<uint32> unwanted_;  // held answers that nobody waits for
	bigtime_t last_;
	uint64 space_seen_ = 0; // by fits()
	Line<Outgoing> line_;
	friend class Line<Outgoing>;
};

} // namespace BPrivate
