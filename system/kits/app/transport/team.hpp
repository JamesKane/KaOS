// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// This team as others see it: its endpoint, what each badge on it is for, and the thread that takes
// the calls (LLD-04.2 §4.2, LLD-04.3 §3.3, §4.2).
#pragma once

#include "../looper/core.hpp"
#include "kernel.hpp"

namespace BPrivate {

// The endpoint and its thread, with the first messenger that leaves the team.
status_t transport_start();
kaos_koid_t own_endpoint();        // 0: not started
kaos_handle_t dispatcher_thread(); // the team's to keep, with GRANT; starts it. 0: no memory
status_t mint_badge(uint64 value, Handle& badge);
void revoke_badges(uint64 value);
// The dispatcher looks at the team's own connections from now on.
void transport_nudge();

// ---- Grants (LLD-04.3 §3.3) ---------------------------------------------------------------------

inline constexpr uint32 kMaxGrants = 65'535;

struct GrantView {
	Ref<LooperCore> core;
	uint32 token = kPreferredToken;
	uint64 cookie = 0;
	uint32 flags = 0;
	uint32 index = 0;
};
// False: the value stands for nothing any more.
bool grant_of(uint64 value, GrantView& grant);
bool hold_grant(uint64 value);  // for a connection's route
void leave_grant(uint64 value); // a badge or a route has gone
uint32 count_grants();

// Fills in where `message` came from, puts it in the looper's queue, or refuses it (§4.2). It has
// the message only if the answer is B_OK.
bool is_command(const BMessage& message);
Delivered& mark_arrival(BMessage& message, const GrantView& grant, Ref<Target> back, uint32 size);
bool refused(BMessage& message, const GrantView& grant); // and has been answered

// ---- What a badge of another kind stands for ----------------------------------------------------

// The handles of an answer that has yet to be sent.
struct Lent {
	std::vector<Handle> made; // for it alone
	std::vector<Ref<Cap>> caps;
};

class Record : public Counted
{
  public:
	~Record() override;
	// Each by the dispatcher; the tag of the answer.
	virtual void gone() {} // the badge's last handle was closed
	virtual uint64 deposit(uint32 number, bool drop, Letter& letter);
	virtual uint64 fetch(uint32 number, uint32 from, Letter& answer, Lent& lent);
	virtual uint64 join(uint64 value, const GrantView& grant, Letter& answer);
	virtual uint64 port_write(Letter& letter, uint64 token, bool& later);

	uint64 value = 0;
};
status_t enter_record(BadgeKind kind, Ref<Record> record); // gives it its value
void drop_record(uint64 value);
Ref<Record> record_of(uint64 value);

inline constexpr uint32 kDropHeld = ~uint32{0}; // `from`: nobody wants it

// Handles that came with messages and are still here.
extern std::atomic<uint32> g_received_handles;
Ref<Cap> received_cap(Handle handle);
Ref<CapSet> received_caps(Letter& letter);

// Up to three of `caps` from `from` on, as the end of `answer`; the first word says how many are
// left. `lent` has what must stay open until it has been sent.
uint64 give_caps(const std::vector<Ref<Cap>>& caps, uint32 from, Letter& answer, Lent& lent);

// The handles of capabilities, for a call.
class SentHandles
{
  public:
	~SentHandles() { (void)leave_made(); }
	status_t add(const Cap& cap);
	size_t size() const { return handles_.size(); }
	kaos_handle_t operator[](size_t i) const { return handles_[i]; }
	std::vector<Handle> leave_made()
	{
		for (Handle& h : made_) {
			(void)(kTransportFlaws.badge_kept ? h.leave() : 0);
		}
		return std::exchange(made_, {});
	}

  private:
	std::vector<kaos_handle_t> handles_;
	std::vector<Handle> made_;
};

#ifdef KAOS_BE_COUNTS // the tests': connections from teams that have closed them, or died
extern std::atomic<uint64> g_senders_gone;
#endif

// ---- The dispatcher's parts ---------------------------------------------------------------------

// CONNECT, at the receiver. The answer's handles are in `made`.
uint64 accept_connection(uint64 value, const GrantView& grant, Letter& letter,
                         std::vector<Handle>& made, Letter& answer);
// A question by a call, and its answer.
std::unique_ptr<ReplyPath> answer_by_token(uint64 token);
void forget_token(ReplyPath& path); // the dispatcher answers itself
// Closes the team's own connections that are idle; how many are left.
size_t close_idle(bigtime_t now);

// The app_server's (LLD-04.2 §5): SESSION on a messenger's badge.
using SessionHandler = uint64 (*)(uint64 cookie, Letter& letter);
void set_session_handler(SessionHandler handler);

// ---- Messages between teams ---------------------------------------------------------------------

struct FlatOut { // a message on its way
	Ref<FlatBuffer> bytes;
	std::vector<Ref<Cap>> caps;
};
status_t flatten(const BMessage& message, const DeliveryOut& out, FlatOut& flat);
// B_NOT_A_MESSAGE. What the header says of the delivery is the caller's to judge.
status_t unflatten(Ref<FlatBuffer> bytes, Ref<CapSet> caps, BMessage& message);
// The last capability, if the message says that it is where the answer should go.
Ref<Target> return_address(const FlatHeader& header, const CapSet& caps);

// What a messenger's capability is here: a handler of this team again, or one of another.
Ref<Target> target_over(Ref<Cap> cap);

} // namespace BPrivate
