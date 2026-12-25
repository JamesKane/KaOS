// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Messengers to other teams: which way a message takes (LLD-04.2 §4.3, §4.4).
//
//   Peer    a team's endpoint: does it answer at all?
//   Road    one of its loopers: the connection to it, if there is one
//   Way     one badge's value, which is one grant: a handler
//
// Each is found again by its number as long as somebody has it.
#include "outgoing.hpp"

#include <AppDefs.h>
#include <Handler.h>
#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace BPrivate {

namespace {

constexpr int kMaxTries = 8; // of a receiver that closes each connection at once

struct Two {
	uint64 a, b;
	bool operator==(const Two&) const = default;
};
struct TwoHash {
	size_t operator()(const Two& k) const
	{
		return size_t((k.a * 0x9E37'79B9'7F4A'7C15 ^ k.b) * 0xC2B2'AE3D'27D4'EB4F);
	}
};
// Does not count: the last one to let go takes it out.
template <class T> struct Known {
	benaphore lock = BENAPHORE_INITIALIZER;
	std::unordered_map<Two, T*, TwoHash> of;

	template <class Make> Ref<T> get(Two key, Make&& make)
	{
		const BenaphoreGuard hold(lock);
		T*& place = of[key];
		if (place == nullptr || !place->hold_if_alive()) {
			try {
				place = make();
			} catch (...) {
				of.erase(key);
				throw;
			}
		}
		return Ref<T>::adopt(place);
	}
	void gone(Two key, const T* object)
	{
		const BenaphoreGuard hold(lock);
		if (const auto found = of.find(key); found != of.end() && found->second == object) {
			of.erase(found);
		}
	}
	static Known& table()
	{
		static auto* const all = new Known;
		return *all;
	}
};

struct Peer final : Counted {
	explicit Peer(kaos_koid_t endpoint_) : endpoint(endpoint_) {}
	~Peer() override { Known<Peer>::table().gone({endpoint, 0}, this); }

	const kaos_koid_t endpoint;
	std::atomic<bigtime_t> suspect_until = 0;
	std::atomic<uint32> connections = 0;
};

struct Road final : Counted {
	Road(Ref<Peer> peer_, uint64 looper_) : peer(std::move(peer_)), looper(looper_) {}
	~Road() override { Known<Road>::table().gone({peer->endpoint, looper}, this); }

	Ref<Outgoing> open(); // the connection that there is, or none
	status_t connect(kaos_handle_t badge, uint64 value, Deadline until);
	void forget(const Outgoing* connection);
	bool hot(); // counts a message

	const Ref<Peer> peer;
	const uint64 looper;

  private:
	benaphore lock_ = BENAPHORE_INITIALIZER; // not held while waiting
	uint32 turn_ = 0;                        // slept on, while another thread connects
	bool opening_ = false;
	Ref<Outgoing> connection_;
	bigtime_t second_ = 0;
	uint32 recent_ = 0;
	bigtime_t not_before_ = 0; // after a refusal
	status_t refusal_ = B_OK;
};

// The team's own connections: those of all roads.
struct Open {
	benaphore lock = BENAPHORE_INITIALIZER;
	std::vector<std::pair<Ref<Road>, Ref<Outgoing>>> all;
};
Open& open_ones()
{
	static auto* const all = new Open;
	return *all;
}

Ref<Outgoing> Road::open()
{
	Ref<Outgoing> c;
	{
		const BenaphoreGuard hold(lock_);
		c = connection_;
	}
	if (c && c->ended()) {
		forget(c.get());
		return {};
	}
	return c;
}
void Road::forget(const Outgoing* connection)
{
	Ref<Outgoing> last; // these let go outside the locks
	Ref<Road> mine;
	{
		const BenaphoreGuard hold(lock_);
		if (connection_.get() == connection) {
			last = std::exchange(connection_, {});
		}
	}
	Ref<Outgoing> listed;
	{
		Open& open = open_ones();
		const BenaphoreGuard hold(open.lock);
		const auto found = std::ranges::find_if(
		    open.all, [&](const auto& o) { return o.second.get() == connection; });
		if (found != open.all.end()) {
			mine = std::exchange(found->first, {});
			listed = std::exchange(found->second, {});
			*found = std::move(open.all.back());
			open.all.pop_back();
		}
	}
	if (listed) {
		(void)peer->connections.fetch_sub(1, std::memory_order_acq_rel);
		drop_record(listed->value);
	}
}
bool Road::hot()
{
	const BenaphoreGuard hold(lock_);
	const bigtime_t now = system_time();
	if (now - second_ >= kSecond) {
		second_ = now;
		recent_ = 0;
	}
	return ++recent_ > kHot && now >= not_before_;
}
status_t Road::connect(kaos_handle_t badge, uint64 value, Deadline until)
{
	for (;;) {
		uint32 seen = 0;
		{
			const BenaphoreGuard hold(lock_);
			if (connection_ && !connection_->ended()) {
				return B_OK;
			}
			if (!opening_) {
				if (system_time() < not_before_) {
					return refusal_;
				}
				opening_ = true;
				break;
			}
			seen = turn_;
		}
		if (until == kNotAtAll) {
			return B_WOULD_BLOCK;
		}
		if (!word_wait(&turn_, seen, until)) {
			return B_TIMED_OUT;
		}
	}
	if (const Ref<Outgoing> old = open()) { // forgets one that has ended
		(void)old;
	}
	status_t status = B_NO_MEMORY;
	Ref<Outgoing> made;
	try {
		made = Ref<Outgoing>::adopt(new Outgoing);
		status = enter_record(BadgeKind::connection, made);
		if (status == B_OK) {
			uint64 number = 0;
			status = made->open(badge, value, number);
			if (status == B_OK && number != looper) {
				status = B_BAD_VALUE;
			}
			if (status == B_OK) {
				Open& open = open_ones();
				const BenaphoreGuard hold(open.lock);
				open.all.emplace_back(Ref<Road>::share(this), made);
				(void)peer->connections.fetch_add(1, std::memory_order_acq_rel);
			}
			if (status != B_OK) {
				drop_record(made->value);
			}
		}
	} catch (const std::bad_alloc&) {
		status = B_NO_MEMORY;
	}
	{
		const BenaphoreGuard hold(lock_);
		opening_ = false;
		__atomic_fetch_add(&turn_, 1, __ATOMIC_RELEASE);
		if (status == B_OK) {
			connection_ = made;
			not_before_ = 0;
		} else {
			refusal_ = status;
			not_before_ = system_time() + (status == B_NO_MEMORY ? 5000 : kSecond);
		}
	}
	word_wake_all(&turn_);
	if (status == B_OK) {
		transport_nudge();
	}
	return status;
}

// ---- One badge ----------------------------------------------------------------------------------

struct Way final : Counted {
	Way(Ref<Cap> cap_, Ref<Peer> peer_, uint64 value_)
	    : cap(std::move(cap_)), peer(std::move(peer_)), value(value_)
	{
	}
	~Way() override;

	status_t send(Sending& s);
	status_t probe();
	Ref<Road> road();
	kaos_handle_t badge() const { return cap->handle(); }

	const Ref<Cap> cap;
	const Ref<Peer> peer;
	const uint64 value;
	std::atomic<team_id> team = 0; // what it says
	std::atomic<bool> keep = false;

  private:
	void found(uint64 looper);
	status_t cold(Sending& s, const FlatPlan& plan, bool& full);

	benaphore lock_ = BENAPHORE_INITIALIZER;
	Ref<Road> road_; // null: the looper's number is not known yet
};

Way::~Way()
{
	Known<Way>::table().gone({peer->endpoint, value}, this);
	if (road_) {
		if (const Ref<Outgoing> c = road_->open()) {
			c->end_route(value);
		}
	}
}
Ref<Road> Way::road()
{
	const BenaphoreGuard hold(lock_);
	return road_;
}
void Way::found(uint64 looper)
{
	Ref<Road> now =
	    Known<Road>::table().get({peer->endpoint, looper}, [&] { return new Road(peer, looper); });
	const BenaphoreGuard hold(lock_);
	if (!road_) {
		road_ = std::move(now);
	}
}
status_t Way::probe()
{
	Letter letter;
	const status_t status = status_of(call(badge(), kProbe, letter, call_deadline(kForEver)));
	if (status == B_OK && letter.count == 3) {
		team = team_id(letter.words[1]);
		found(letter.words[2]);
	}
	return status == B_OK && letter.count != 3 ? status_t(B_BAD_VALUE) : status;
}

// §4.3. `full`: the looper is at its capacity, and the message was not taken.
status_t Way::cold(Sending& s, const FlatPlan& plan, bool& full)
{
	DeliveryOut out;
	out.flags = s.flags;
	out.reply_to = s.back;
	const MessageData* const data = MessageAccess::data(s.message);
	Letter letter;
	std::vector<Ref<Cap>> to_send;
	SentHandles handles;
	status_t status = write_flat(data, s.message.what, out, plan,
	                             reinterpret_cast<std::byte*>(letter.words), &to_send);
	for (const Ref<Cap>& one : to_send) {
		status = status != B_OK ? status : one ? handles.add(*one) : status_t(B_BAD_VALUE);
	}
	if (status != B_OK) {
		return status;
	}
	letter.count = plan.size / 8;
	for (size_t i = 0; i < handles.size(); i++) {
		letter.add_cap(handles[i]);
	}
	const bool prompt = s.until == kNotAtAll;
	const Called called =
	    s.asks ? call(badge(), kAsk, letter,
		              s.until == kForEver || s.answer_until == kForEver ? kForEver : s.answer_until)
		       : call(badge(), kMessage, letter, call_deadline(s.until), prompt);
	if (!s.asks) {
		if (called.status == KAOS_TIMED_OUT) {
			peer->suspect_until = system_time() + kSuspect;
		} else if (called.ok()) {
			peer->suspect_until = 0;
		}
	}
	if (called.status == KAOS_CANCELED && s.asks) {
		return take_no_answer(s);
	}
	full = called.ok() && called.tag == kWouldBlock;
	status = status_of(called);
	if (!called.ok() || !s.asks || called.tag < kAnswer) {
		if (status == B_OK && letter.count == 1) {
			found(letter.words[0]);
		}
		return s.asks && status == B_OK ? status_t(B_BAD_REPLY) : status;
	}
	if (called.tag == kNoAnswer) {
		return take_no_answer(s);
	}
	auto bytes = Ref<FlatBuffer>();
	auto came = Ref<CapSet>::adopt(new CapSet);
	if (called.tag == kAnswer) {
		bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(letter.plain() * 8));
		std::memcpy(bytes->data(), letter.words, size_t{letter.plain()} * 8);
		came = received_caps(letter);
		return take_answer(bytes, came, s);
	}
	const bool held = called.tag == kAnswerHeld;
	const uint64 size = letter.words[0];
	if (letter.plain() != (held ? 2U : 1U) || letter.caps == 0 || size > kMaxFlatSize) {
		return B_BAD_REPLY;
	}
	// More than three capabilities, and maybe their message in the first: it is if there is one
	// more than the message has, which its own check finds.
	if (held) {
		const uint64 count = letter.words[1];
		const Handle from = letter.take(0);
		status = fetch_all(from.get(), 0, *came);
		if (status != B_OK || came->caps.size() != count) {
			return status == B_OK || status == B_BAD_PORT_ID ? status_t(B_BAD_REPLY) : status;
		}
	} else {
		came = received_caps(letter);
	}
	status = bytes_of(came, uint32(size), bytes);
	return status == B_OK ? take_answer(bytes, came, s) : status;
}

status_t Way::send(Sending& s)
{
	if (s.back && !s.back->valid()) {
		s.back = {};
	}
	DeliveryOut out;
	out.reply_to = s.back;
	FlatPlan plan;
	status_t status = plan_flat(MessageAccess::data(s.message), out, true, plan);
	if (status != B_OK) {
		return status;
	}
	const bool too_big = plan.caps > kCallCaps || plan.size / 8 + plan.caps > kCallWords;
	bool full = false;
	for (int tries = 0; tries < kMaxTries;) {
		Ref<Road> to = road();
		if (!to && (too_big || full || keep || peer->connections != 0) &&
		    (too_big || !kTransportFlaws.no_probe)) { // cold() has no place for a big one
			// Also for the order: what this thread sent before by another messenger may still be in
			// a ring.
			status = probe();
			to = road();
			if (status != B_OK || !to) {
				return status == B_OK ? status_t(B_BAD_VALUE) : status;
			}
		}
		if (const Ref<Outgoing> c = to ? to->open() : Ref<Outgoing>()) {
			bool busy = false;
			if (kTransportFlaws.cold_past_lock) {
				busy = !c->try_lock();
				if (!busy) {
					c->unlock();
				}
			}
			if (!busy || too_big) {
				status = c->send(badge(), value, s);
				if (status != kAnotherWay) {
					return status;
				}
				to->forget(c.get());
				tries++;
				continue;
			}
		}
		const bool hot = to && !s.asks && !too_big && !full && to->hot();
		if (to && (too_big || full || keep || hot)) {
			status = to->connect(badge(), value, s.until);
			if (status == B_OK) {
				continue;
			}
			if (too_big) {
				return status;
			}
			if (full) { // no ring to wait in
				if (s.until == kNotAtAll || (s.until != kForEver && now_ns() >= s.until)) {
					return s.until == kNotAtAll ? B_WOULD_BLOCK : B_TIMED_OUT;
				}
				(void)snooze(5000);
			}
		}
		if (s.until == kNotAtAll && system_time() < peer->suspect_until) {
			return B_WOULD_BLOCK;
		}
		full = false;
		status = cold(s, plan, full);
		if (!full || s.until == kNotAtAll) {
			return status;
		}
	}
	return s.until == kNotAtAll ? B_WOULD_BLOCK : B_TIMED_OUT;
}

// ---- The target ---------------------------------------------------------------------------------

class RemoteTarget final : public Target
{
  public:
	explicit RemoteTarget(Ref<Way> way) : way_(std::move(way)) {}

	status_t handle_to_send(kaos_handle_t& handle, bool& made) const override
	{
		return way_->cap->handle_to_send(handle, made);
	}
	kaos_handle_t handle() const override { return way_->badge(); }
	bool local() const override { return false; }
	bool valid() const override
	{
		kaos_cap_info info{};
		return facts_of(way_->badge(), info);
	}
	team_id team() const override
	{
		if (way_->team == 0 && way_->probe() != B_OK) {
			return B_BAD_TEAM_ID;
		}
		return way_->team;
	}
	bool same(const Target& other) const override
	{
		const auto* const o = dynamic_cast<const RemoteTarget*>(&other);
		return o != nullptr && o->way_->value == way_->value &&
		       o->way_->peer->endpoint == way_->peer->endpoint;
	}
	uint32 hash() const override { return uint32(TwoHash{}({way_->peer->endpoint, way_->value})); }
	void set_connection(bool keep) override { way_->keep = keep; }
	status_t send(const BMessage& message, SendOptions&& options) override
	{
		Sending s{.message = message,
		          .flags = flags_of(message, options),
		          .back = std::move(options.back),
		          .until = deadline_in(options.timeout),
		          .asked = {}};
		return way_->send(s);
	}
	status_t ask(const BMessage& message, SendOptions&& options, BMessage& reply,
	             bigtime_t answer_timeout) override
	{
		const Deadline until = deadline_in(options.timeout);
		const Deadline answer = deadline_in(answer_timeout);
		const bool ever = until == kForEver || answer == kForEver;
		Sending s{.message = message,
		          .flags = flags_of(message, options),
		          .back = std::move(options.back),
		          .until = until,
		          .asks = true,
		          .answer_until = ever ? answer
		                               : deadline_in(std::max<bigtime_t>(options.timeout, 0) +
		                                             std::max<bigtime_t>(answer_timeout, 0)),
		          .reply = &reply,
		          .asked = Ref<Target>::share(this)};
		return way_->send(s);
	}

  private:
	static uint32 flags_of(const BMessage&, const SendOptions& options)
	{
		return options.is_reply ? kIsReply : 0;
	}
	Ref<Way> way_;
};

} // namespace

Ref<Target> target_over(Ref<Cap> cap)
{
	if (!cap) {
		return {};
	}
	if (auto* const target = dynamic_cast<Target*>(cap.get())) {
		return Ref<Target>::share(target);
	}
	kaos_cap_info info{};
	if (cap->handle() == 0 || !facts_of(cap->handle(), info) || info.kind != KAOS_KIND_BADGE) {
		return {};
	}
	const uint64 endpoint = info.aux0;
	const uint64 value = info.aux1;
	GrantView grant;
	if (endpoint == own_endpoint() && grant_of(value, grant)) { // one of this team's own came back
		return Ref<Target>::adopt(
		    new LocalTarget(std::move(grant.core), grant.token, grant.cookie, grant.flags));
	}
	const Ref<Peer> peer =
	    Known<Peer>::table().get({endpoint, 0}, [&] { return new Peer(endpoint); });
	return Ref<Target>::adopt(new RemoteTarget(Known<Way>::table().get(
	    {endpoint, value}, [&] { return new Way(std::move(cap), peer, value); })));
}

size_t close_idle(bigtime_t now)
{
	std::vector<std::pair<Ref<Road>, Ref<Outgoing>>> all;
	size_t left = 0;
	try {
		Open& open = open_ones();
		const BenaphoreGuard hold(open.lock);
		all = open.all;
	} catch (const std::bad_alloc&) {
		return 1; // next time
	}
	for (auto& [road, connection] : all) {
		if (connection->ended() || connection->close_if_idle(now)) {
			road->forget(connection.get());
		} else {
			left++;
		}
	}
	return left;
}

} // namespace BPrivate
