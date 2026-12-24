// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The receiving side of a connection (LLD-04.2 §4.4, §4.6, §4.7, §4.9), and answers to questions
// that came by a call (§4.3). It never calls the other side: what it has to give is fetched.
#include "closing.hpp"
#include "team.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <kaos/abi/calls.h>
#include <kaos/abi/syscall.h>
#include <kaos/ring/user_world.hpp>
#include <map>

namespace BPrivate {

namespace {

using kaos::ring::there;
using kaos::ring::UserWorld;

constexpr uint32 kMaxDeposited = 8192; // on one connection

// What waits to be fetched.
struct Held {
	std::vector<Ref<Cap>> caps;
	uint64 bytes = 0; // of the message, if its Memory is the first
};

status_t memory_of(FlatBuffer& bytes, Ref<Cap>& cap)
{
	Handle memory;
	Mapping mapping;
	const status_t status = make_memory(bytes.size(), memory, mapping);
	if (status == B_OK) {
		std::memcpy(mapping.at(), bytes.data(), bytes.size());
		cap = Ref<Cap>::adopt(new SharedHandle(memory.get()));
		[[maybe_unused]] const kaos_handle_t now_its = memory.leave();
	}
	return status;
}

// An answer goes with a return address of its own only if the program named one: that it came from
// who was asked, the asker knows.
DeliveryOut delivery_of_answer(const BMessage& answer)
{
	DeliveryOut out{.flags = kIsReply, .reply_id = 0, .route = 0, .reply_to = {}};
	const Delivered* const d = delivery_of(answer);
	if (d != nullptr && d->back && d->back->valid() &&
	    d->back.get() != MessengerAccess::target(be_app_messenger).get()) {
		out.reply_to = d->back;
	}
	return out;
}

class Incoming;

// The looper's view of it.
class RingSource final : public Source
{
  public:
	explicit RingSource(Ref<Incoming> from) : from_(std::move(from)) {}
	~RingSource() override;
	Got take(BMessage*& message) override;
	bool arm() override;
	void disarm() override;
	void close() override;
	bigtime_t quiet_since() const override;
	bool take_back() override;

  private:
	Ref<Incoming> from_;
};

class Incoming final : public Record
{
  public:
	Incoming(Ref<LooperCore> core, const Shape& shape, uint64 cookie)
	    : core_(std::move(core)), shape_(shape), cookie_(cookie), last_(system_time())
	{
		(void)core_->connections.fetch_add(1, std::memory_order_relaxed);
	}
	~Incoming() override { (void)core_->connections.fetch_sub(1, std::memory_order_relaxed); }

	status_t open(Letter& letter, uint64 route, uint8 bit, Handle& region, Handle& bell); // §4.4
	void set_source(Source* source) { source_ = source; }

	// ---- The dispatcher's ----
	void gone() override;
	uint64 deposit(uint32 number, bool drop, Letter& letter) override;
	uint64 fetch(uint32 number, uint32 from, Letter& answer, Lent& lent) override;
	uint64 join(uint64 value, const GrantView& grant, Letter& answer) override;

	// ---- The looper's ----
	Source::Got take(BMessage*& message);
	bool arm();
	void disarm() { there(ring_).end_wait(); }
	void close();
	bigtime_t quiet_since() const { return last_; }
	bool take_back();

	// ---- Any thread's ----
	status_t answer(uint32 id, const BMessage& reply);
	status_t no_answer(uint32 id);

  private:
	using Deposit = std::vector<Handle>;

	Source::Got broken(const char* what);
	bool end_of_address(uint32 number);
	bool end_of_route(uint32 number);
	bool read(const SendSlot& slot, BMessage*& message, const char*& why);
	bool take_deposit(uint32 number, Deposit& deposit);
	std::byte* state() const { return mine_.at(region_.state); }
	// Under the lock.
	status_t put(ReplySlotWire& slot, uint32 bytes);

	const Ref<LooperCore> core_;
	Source* source_ = nullptr;
	const Shape shape_;
	const uint64 cookie_;
	Region region_{0, 0};    // of R
	Region theirs_at_{0, 0}; // of S
	Mapping theirs_, mine_;
	Handle bell_;                                         // rings the sender
	Handle badge_;                                        // the sender hears of its end
	std::optional<kaos::ring::Consumer<UserWorld>> ring_; // the looper's thread alone
	uint64 taken_ = 0;
	bigtime_t last_;
	std::atomic<bool> gone_ = false;
	std::atomic<bool> broken_ = false;
	std::map<uint32, Ref<Target>> addresses_; // the looper's thread alone

	benaphore lock_ = BENAPHORE_INITIALIZER; // innermost, but for what a queue's lock is
	bool closed_ = false;
	std::optional<kaos::ring::Producer<UserWorld>> replies_;
	Arena arena_{0, 1};
	uint64 answered_ = 0; // slots
	uint32 owed_ = 0;
	std::vector<uint64> routes_; // badge values; 0: free
	std::map<uint32, Deposit> deposits_;
	uint32 deposited_ = 0;
	std::map<uint32, Held> held_;
	uint64 held_bytes_ = 0;
	uint32 next_held_ = 0;
};

// ---- Its connections ----------------------------------------------------------------------------

struct All {
	benaphore lock = BENAPHORE_INITIALIZER;
	std::map<std::pair<uint64, uint64>, uint32> by_cookie; // (looper, cookie): how many
};
All& all()
{
	static auto* const s_all = new All;
	return *s_all;
}
bool count_cookie(const LooperCore& core, uint64 cookie, bool up)
{
	if (cookie == 0) {
		return true;
	}
	const BenaphoreGuard hold(all().lock);
	const std::pair key(core.serial, cookie);
	if (up) {
		uint32& n = all().by_cookie[key];
		if (n >= kPerCookie) {
			return false;
		}
		n++;
	} else if (--all().by_cookie[key] == 0) {
		all().by_cookie.erase(key);
	}
	return true;
}

status_t Incoming::open(Letter& letter, uint64 route, uint8 bit, Handle& region, Handle& bell)
{
	region_ = Region(shape_.reply_slots, shape_.reply_arena);
	theirs_at_ = Region(shape_.send_slots, shape_.send_arena);
	const Handle s = letter.take(0);
	bell_ = letter.take(1);
	badge_ = letter.take(2);
	kaos_cap_info info{};
	if (!facts_of(bell_.get(), info) || info.kind != KAOS_KIND_DOORBELL ||
	    !facts_of(badge_.get(), info) || info.kind != KAOS_KIND_BADGE) {
		return B_BAD_VALUE;
	}
	status_t status = map_theirs(s.get(), theirs_at_.bytes, theirs_);
	if (status == B_OK) {
		status = make_memory(region_.bytes, region, mine_);
	}
	if (status == B_OK) {
		status = make_bell(core_->signal, uint64{1} << bit, bell);
	}
	if (status != B_OK) {
		return status;
	}
	using Send = kaos::ring::Consumer<UserWorld>;
	using Reply = kaos::ring::Producer<UserWorld>;
	(void)Reply::format(mine_.at(), region_.producer, kSlotSize, shape_.reply_slots, kReplyFormat);
	(void)Send::format(mine_.at(region_.consumer), Region::kConsumerPart);
	ring_ = Send::attach(mine_.at(region_.consumer), Region::kConsumerPart, theirs_.at(),
	                     theirs_at_.producer, kSlotSize, kSendFormat);
	replies_ = Reply::attach(mine_.at(), region_.producer, theirs_.at(theirs_at_.consumer),
	                         Region::kConsumerPart, kSlotSize, kReplyFormat);
	if (!ring_ || !replies_ || there(ring_).slot_count() != shape_.send_slots) {
		return B_BAD_VALUE;
	}
	arena_ = Arena(shape_.reply_arena, shape_.reply_slots);
	if (kTransportFlaws.route_unheld || hold_grant(route)) {
		routes_.push_back(route);
	}
	return routes_.empty() ? B_BAD_PORT_ID : B_OK;
}

// ---- The dispatcher's -------------------------------------------------------------------------

void Incoming::gone() // the sender closed it, or died
{
#ifdef KAOS_BE_COUNTS
	(void)g_senders_gone.fetch_add(1, std::memory_order_acq_rel);
#endif
	gone_.store(true, std::memory_order_release);
	{
		const BenaphoreGuard hold(lock_);
		if (closed_) {
			return;
		}
	}
	looper_source_gone(*core_, source_);
}
uint64 Incoming::deposit(uint32 number, bool drop, Letter& letter)
{
	std::vector<Deposit> old; // closed outside the lock
	const BenaphoreGuard hold(lock_);
	if (closed_) {
		return kNotFound;
	}
	if (drop) {
		if (const auto found = deposits_.find(number); found != deposits_.end()) {
			deposited_ -= uint32(found->second.size());
			g_received_handles.fetch_sub(uint32(found->second.size()), std::memory_order_relaxed);
			old.push_back(std::move(found->second));
			deposits_.erase(found);
		}
		return kDone;
	}
	if (number == 0 || letter.caps == 0) {
		return kBadRequest;
	}
	if (!kTransportFlaws.any_handles &&
	    (deposited_ + letter.caps > kMaxDeposited + 1 ||
	     g_received_handles.load(std::memory_order_relaxed) + letter.caps > kTeamHandles)) {
		return kWouldBlock;
	}
	Deposit& d = deposits_[number];
	d.reserve(d.size() + letter.caps);
	for (uint32 i = 0; i < letter.caps; i++) {
		d.push_back(letter.take(i));
	}
	deposited_ += letter.caps;
	(void)g_received_handles.fetch_add(letter.caps, std::memory_order_relaxed);
	return kDone;
}
uint64 Incoming::fetch(uint32 number, uint32 from, Letter& answer, Lent& lent)
{
	Held done; // let go of outside the lock
	Held these;
	{
		const BenaphoreGuard hold(lock_);
		const auto found = held_.find(number);
		if (found == held_.end()) {
			return kNotFound;
		}
		if (from == kDropHeld || size_t{from} + kCallCaps >= found->second.caps.size()) {
			done = std::move(found->second);
			held_bytes_ -= done.bytes;
			held_.erase(found);
		} else {
			these.caps.assign(found->second.caps.begin() + from,
			                  found->second.caps.begin() + from + kCallCaps);
		}
	}
	if (from == kDropHeld) {
		answer.add(0);
		return kDone;
	}
	if (!done.caps.empty()) {
		return give_caps(done.caps, from, answer, lent);
	}
	const uint64 tag = give_caps(these.caps, 0, answer, lent);
	answer.words[0] = 1; // there are more
	return tag;
}
uint64 Incoming::join(uint64 value, const GrantView& grant, Letter& answer)
{
	if (grant.core.get() != core_.get()) {
		answer.add(grant.core->serial);
		return kOther;
	}
	const BenaphoreGuard hold(lock_);
	if (closed_) {
		return kNotFound;
	}
	auto free = std::ranges::find(routes_, 0);
	if (free == routes_.end()) {
		if (routes_.size() >= kMaxRoutes) {
			return kLimit;
		}
		routes_.push_back(0);
		free = routes_.end() - 1;
	}
	if (!kTransportFlaws.route_unheld && !hold_grant(value)) {
		return kNotFound;
	}
	*free = value;
	answer.add(0);
	answer.add(uint64(free - routes_.begin()) + 1);
	return kDone;
}

// ---- The looper's -------------------------------------------------------------------------------

Source::Got Incoming::broken(const char* what)
{
	char text[160];
	(void)std::snprintf(text, sizeof text, "looper '%s': a connection is closed: %s", core_->name,
	                    what);
	report(text);
	broken_ = true;
	return Source::Got::closed;
}
bool Incoming::take_deposit(uint32 number, Deposit& deposit)
{
	const BenaphoreGuard hold(lock_);
	const auto found = deposits_.find(number);
	if (found == deposits_.end()) {
		return false;
	}
	deposit = std::move(found->second);
	deposits_.erase(found);
	deposited_ -= uint32(deposit.size());
	(void)g_received_handles.fetch_sub(uint32(deposit.size()), std::memory_order_relaxed);
	return true;
}
bool Incoming::end_of_route(uint32 number)
{
	uint64 value = 0;
	{
		const BenaphoreGuard hold(lock_);
		if (number == 0 || number > routes_.size()) {
			return false;
		}
		value = std::exchange(routes_[number - 1], 0);
	}
	if (value != 0 && !kTransportFlaws.route_unheld) {
		leave_grant(value);
	}
	return value != 0;
}
bool Incoming::end_of_address(uint32 number)
{
	return addresses_.erase(number) != 0;
}

// Copies first, and looks at the copy alone: the sender can write at any time.
bool Incoming::read(const SendSlot& slot, BMessage*& out, const char*& why)
{
	const bool large = (slot.flags & kSlotLarge) != 0;
	const auto wrong = [&](const char* what) {
		why = what;
		return false;
	};
	if (slot.offset % 8 != 0 || slot.size % 8 != 0 || slot.size < sizeof(FlatHeader) ||
	    slot.size > (large ? kMaxFlatSize : shape_.send_piece()) || slot.value != 0 ||
	    (large ? slot.offset != 0 : uint64{slot.offset} + slot.size > shape_.send_arena)) {
		return wrong("a slot that names no message");
	}
	Deposit deposit;
	if (slot.deposit != 0 && !take_deposit(slot.deposit, deposit)) {
		return wrong("a deposit that was not made");
	}
	Mapping memory;
	const std::byte* from = theirs_.at(theirs_at_.arena + slot.offset);
	if (large) {
		if (deposit.empty() || map_theirs(deposit[0].get(), slot.size, memory) != B_OK) {
			return wrong("the memory of a large message");
		}
		from = memory.at();
		deposit.erase(deposit.begin());
	}
	auto bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(slot.size));
	UserWorld::copy(bytes->data(), from, slot.size);
	const auto caps = Ref<CapSet>::adopt(new CapSet);
	caps->caps.reserve(deposit.size());
	for (Handle& h : deposit) {
		caps->caps.push_back(received_cap(std::move(h)));
	}
	auto message = std::make_unique<BMessage>();
	if (unflatten(bytes, caps, *message) != B_OK) {
		return wrong("bytes that are no message");
	}
	if (kTransportFlaws.checked_first) {
		UserWorld::copy(bytes->data(), from, slot.size);
	}
	const FlatHeader& h = header_of(*bytes);
	const uint32 id = h.reply_id;
	uint64 value = 0;
	bool dead_asker = false;
	{
		const BenaphoreGuard hold(lock_);
		value = h.route == 0 || h.route > routes_.size() ? 0 : routes_[h.route - 1];
		if (value != 0 && id != 0) {
			dead_asker = gone_.load(std::memory_order_acquire);
			owed_++;
		}
		if (owed_ > shape_.reply_slots) {
			return wrong("more questions than answers have room");
		}
	}
	if (value == 0) {
		return wrong("a route that was not given out");
	}
	if ((id != 0) != ((h.flags & kReplyWanted) != 0) || (slot.address != 0 && h.reply_cap != 0)) {
		return wrong("a question without a number");
	}
	Ref<Target> back;
	if (slot.address != 0) {
		auto known = addresses_.find(slot.address);
		if (known == addresses_.end()) {
			Deposit one;
			if (addresses_.size() >= kMaxAddresses || !take_deposit(slot.address, one) ||
			    one.size() != 1) {
				return wrong("a return address that was not sent");
			}
			known = addresses_.emplace(slot.address, target_over(received_cap(std::move(one[0]))))
			            .first;
		}
		back = known->second;
	} else {
		back = return_address(h, *caps);
	}
	GrantView grant;
	const bool lives = grant_of(value, grant);
	if (!lives || dead_asker) { // the handler's team knows no such value, or nobody waits
		if (id != 0) {
			(void)no_answer(id);
		}
		return true;
	}
	Delivered& d = mark_arrival(*message, grant, std::move(back), slot.size);
	if (id != 0) {
		class RingPath final : public ReplyPath
		{
		  public:
			RingPath(Ref<Incoming> on, uint32 id) : on_(std::move(on)), id_(id) {}
			status_t answer(BMessage&& reply) override
			{
				const MessageData* const data = MessageAccess::data(reply);
				return reply.what == B_NO_REPLY && (data == nullptr || data->fields.empty())
				           ? on_->no_answer(id_)
						   : on_->answer(id_, reply);
			}

		  private:
			Ref<Incoming> on_;
			uint32 id_;
		};
		d.debt = std::make_unique<RingPath>(Ref<Incoming>::share(this), id);
		d.was_waited_for = true;
	}
	if (!refused(*message, grant)) {
		out = message.release();
	}
	return true;
}

Source::Got Incoming::take(BMessage*& message)
{
	message = nullptr;
	const bool gone = gone_.load(std::memory_order_acquire); // before the look
	auto& ring = there(ring_);
	if (broken_ || (gone && kTransportFlaws.drop_at_gone)) {
		return Source::Got::closed;
	}
	if (ring.ready() == 0) {
		return ring.broken() ? broken("a cursor that cannot be")
		       : gone        ? Source::Got::closed
		                     : Source::Got::empty;
	}
	last_ = system_time();
	SendSlot slot{};
	ring.get(0, &slot);
	const char* why = "a slot of no kind";
	bool good = false;
	if (slot.reserved == 0) {
		switch (slot.kind) {
		case kSlotMessage:
			try {
				good = (slot.flags | kSlotLarge) == kSlotLarge && read(slot, message, why);
			} catch (const std::bad_alloc&) {
				why = "there is no memory for a message";
			}
			break;
		case kSlotEndRoute:
			good = slot.flags == 0 && end_of_route(slot.value);
			break;
		case kSlotEndAddress:
			good = slot.flags == 0 && end_of_address(slot.value);
			break;
		default:
			break;
		}
	}
	if (!good) {
		return broken(why);
	}
	taken_++;
	if (ring.release(1)) {
		BPrivate::ring(bell_);
	}
	return Source::Got::message; // maybe none, but there may be more
}
bool Incoming::arm()
{
	return !gone_.load(std::memory_order_acquire) &&
	       there(ring_).prepare_wait(1) == kaos::ring::Wait::sleep;
}
bool Incoming::take_back()
{
	const BenaphoreGuard hold(lock_);
	return owed_ == 0 && deposits_.empty() && held_.empty() && !broken_ &&
	       BPrivate::take_back<UserWorld>(state(), theirs_.at(kaos::ring::layout::tail), taken_);
}
void Incoming::close()
{
	std::vector<uint64> routes;
	std::map<uint32, Deposit> deposits;
	std::map<uint32, Held> held;
	{
		const BenaphoreGuard hold(lock_);
		if (std::exchange(closed_, true)) {
			return;
		}
		if (mine_ && UserWorld::load(state(), kaos::sync::Order::relaxed) != kClosed) {
			UserWorld::store(state(), kGone, kaos::sync::Order::release);
			BPrivate::ring(bell_); // whether or not somebody asked for it
		}
		routes.swap(routes_);
		deposits.swap(deposits_);
		held.swap(held_);
		(void)g_received_handles.fetch_sub(std::exchange(deposited_, 0), std::memory_order_relaxed);
		replies_.reset();
		mine_ = {};
		theirs_ = {};
		bell_.reset();
		badge_.reset();
	}
	addresses_.clear();
	for (const uint64 value : routes) {
		if (value != 0 && !kTransportFlaws.route_unheld) {
			leave_grant(value);
		}
	}
	(void)count_cookie(*core_, cookie_, false);
	drop_record(value);
}

// ---- Answers (§4.7) -----------------------------------------------------------------------------

status_t Incoming::put(ReplySlotWire& slot, uint32 bytes)
{
	auto& ring = there(replies_);
	if (ring.space() == 0) { // the asker says that it has read less than it has
		broken_ = true;
		looper_source_gone(*core_, source_);
		return B_BAD_PORT_ID;
	}
	arena_.take(answered_++, bytes);
	owed_ -= owed_ == 0 ? 0 : 1;
	ring.put(0, &slot);
	if (ring.publish(1)) {
		BPrivate::ring(bell_);
	}
	return B_OK;
}
status_t Incoming::no_answer(uint32 id)
{
	const BenaphoreGuard hold(lock_);
	ReplySlotWire slot{};
	slot.kind = kSlotNoAnswer;
	slot.reply_id = id;
	return closed_ ? B_BAD_PORT_ID : put(slot, 0);
}
status_t Incoming::answer(uint32 id, const BMessage& reply)
{
	if (kTransportFlaws.answers_deposited) {
		Letter letter;
		letter.add(id);
		(void)call(badge_.get(), kDeposit, letter, call_deadline(kForEver));
	}
	DeliveryOut out = delivery_of_answer(reply);
	out.reply_id = id;
	FlatOut flat;
	Ref<Cap> memory;
	std::map<uint32, Held>::node_type node; // made without the lock
	status_t status = B_NO_MEMORY;
	try {
		status = flatten(reply, out, flat);
		if (status == B_OK && (flat.bytes->size() > shape_.reply_piece())) {
			status = memory_of(*flat.bytes, memory);
		}
		for (int tries = 0; status == B_OK && tries < 2; tries++) {
			const BenaphoreGuard hold(lock_);
			if (closed_) {
				return B_BAD_PORT_ID;
			}
			const uint32 size = flat.bytes->size();
			auto& ring = there(replies_);
			arena_.released(answered_, shape_.reply_slots - ring.space());
			const auto place = memory ? std::nullopt : arena_.place(size);
			if (!memory && !place) {
				status = memory_of(*flat.bytes, memory); // nobody has read what is there
				continue;
			}
			ReplySlotWire slot{};
			slot.kind = kSlotAnswer;
			slot.reply_id = id;
			slot.size = size;
			if (place) {
				slot.offset = *place;
				UserWorld::copy(mine_.at(region_.arena + *place), flat.bytes->data(), size);
			}
			const uint64 kept = memory ? size : 0;
			if (memory || !flat.caps.empty()) {
				if (!held_.empty() && held_bytes_ + kept > kHeldBytes) {
					status = B_NO_MEMORY;
					break;
				}
				Held held{.caps = {}, .bytes = kept};
				held.caps.reserve(flat.caps.size() + 1);
				if (memory) {
					held.caps.push_back(memory);
					slot.flags |= kSlotLarge;
				}
				held.caps.insert(held.caps.end(), flat.caps.begin(), flat.caps.end());
				next_held_ += next_held_ == UINT32_MAX ? 2 : 1;
				held_.emplace(next_held_, std::move(held));
				held_bytes_ += kept;
				slot.held = next_held_;
				slot.flags |= kSlotHeld;
			}
			return put(slot, place ? size : 0);
		}
	} catch (const std::bad_alloc&) {
		status = B_NO_MEMORY;
	}
	(void)no_answer(id); // who asked is told that there will be none
	return status == B_OK ? B_NO_MEMORY : status;
}

// ---- RingSource ---------------------------------------------------------------------------------

RingSource::~RingSource() = default;
Source::Got RingSource::take(BMessage*& message)
{
	return from_->take(message);
}
bool RingSource::arm()
{
	return from_->arm();
}
void RingSource::disarm()
{
	from_->disarm();
}
void RingSource::close()
{
	from_->close();
}
bigtime_t RingSource::quiet_since() const
{
	return from_->quiet_since();
}
bool RingSource::take_back()
{
	return from_->take_back();
}

} // namespace

// ---- CONNECT ------------------------------------------------------------------------------------

uint64 accept_connection(uint64 value, const GrantView& grant, Letter& letter,
                         std::vector<Handle>& made, Letter& answer)
{
	if (letter.count != 6 || letter.caps != 3 || letter.words[0] != kWireVersion) {
		return kBadRequest;
	}
	const Shape shape{.send_slots = uint32(letter.words[1]),
	                  .reply_slots = uint32(letter.words[1] >> 32),
	                  .send_arena = uint32(letter.words[2]),
	                  .reply_arena = uint32(letter.words[2] >> 32)};
	if (!shape.valid()) {
		return kBadRequest;
	}
	if (grant.core->connections.load(std::memory_order_relaxed) >= kConnectionsHard ||
	    !count_cookie(*grant.core, grant.cookie, true)) {
		return kLimit;
	}
	Handle region;
	Handle bell;
	Handle badge;
	Ref<Incoming> side;
	status_t status = B_NO_MEMORY;
	try {
		side = Ref<Incoming>::adopt(new Incoming(grant.core, shape, grant.cookie));
		const auto bit =
		    uint8(grant.core->next_bit.fetch_add(1, std::memory_order_relaxed) % kSourceBits);
		status = side->open(letter, value, bit, region, bell);
		if (status == B_OK) {
			status = enter_record(BadgeKind::connection, side);
		}
		if (status == B_OK) {
			status = mint_badge(side->value, badge);
		}
		if (status == B_OK) {
			made.reserve(3);
			auto source = std::make_unique<RingSource>(side);
			source->bit = bit;
			side->set_source(source.get());
			status = looper_add_source(*grant.core, std::move(source));
		}
	} catch (const std::bad_alloc&) {
		status = B_NO_MEMORY;
	}
	if (status != B_OK) {
		if (side) {
			side->close();
		} else {
			(void)count_cookie(*grant.core, grant.cookie, false);
		}
		return status == B_BAD_VALUE ? kBadRequest : status == B_NO_MEMORY ? kNoMemory : kNotFound;
	}
	answer.add(grant.core->serial);
	answer.add(1); // the route of this badge
	Handle readable;
	if (copy_with(region.get(), kReadOnlyGrant, readable) != B_OK) {
		return kNoMemory; // the badge goes, and with it the connection
	}
	answer.add_cap(readable.get());
	answer.add_cap(bell.get());
	answer.add_cap(badge.get());
	made.push_back(std::move(readable));
	made.push_back(std::move(bell));
	made.push_back(std::move(badge));
	return kDone;
}

// ---- Questions by a call (§4.3) -----------------------------------------------------------------

namespace {

class HeldAnswer final : public Record
{
  public:
	explicit HeldAnswer(std::vector<Ref<Cap>> caps) : caps_(std::move(caps)) {}
	void gone() override { drop_record(value); }
	uint64 fetch(uint32, uint32 from, Letter& answer, Lent& lent) override
	{
		return give_caps(caps_, from, answer, lent);
	}

  private:
	const std::vector<Ref<Cap>> caps_;
};

class TokenPath final : public ReplyPath
{
  public:
	explicit TokenPath(uint64 token) : token_(token) {}
	~TokenPath() override
	{
		if (token_ != 0) {
			(void)send(kNoAnswer, {});
		}
	}
	void forget() { token_ = 0; }
	status_t answer(BMessage&& reply) override
	{
		status_t status = B_NO_MEMORY;
		try {
			status = give(reply);
		} catch (const std::bad_alloc&) {
			status = B_NO_MEMORY;
		}
		if (token_ != 0) {
			(void)send(kNoAnswer, {});
		}
		return status;
	}

  private:
	status_t send(uint64 tag, const Letter& letter)
	{
		const uint64 meta = letter.send();
		const kaos_sysret r =
		    kaos_syscall(KAOS_SYS_IPC_REPLY, std::exchange(token_, 0), tag, meta, 0, 0, 0);
		// REVOKED: nobody waits any more, which is no fault of who answers.
		return r.status == KAOS_NO_RIGHTS ? B_PERMISSION_DENIED : B_OK;
	}
	status_t give(const BMessage& reply)
	{
		const MessageData* const data = MessageAccess::data(reply);
		if (reply.what == B_NO_REPLY && (data == nullptr || data->fields.empty())) {
			return send(kNoAnswer, {});
		}
		FlatOut flat;
		status_t status = flatten(reply, delivery_of_answer(reply), flat);
		if (status != B_OK) {
			return status;
		}
		Letter letter;
		const uint32 size = flat.bytes->size();
		const bool in_words =
		    flat.caps.size() <= kCallCaps && size / 8 + flat.caps.size() <= kCallWords;
		if (in_words) {
			std::memcpy(letter.words, flat.bytes->data(), size);
			letter.count = size / 8;
		} else {
			Ref<Cap> memory;
			status = memory_of(*flat.bytes, memory);
			if (status != B_OK) {
				return status;
			}
			flat.caps.insert(flat.caps.begin(), std::move(memory));
			letter.add(size);
		}
		if (flat.caps.size() > kCallCaps) {
			letter.add(flat.caps.size());
			auto held = Ref<HeldAnswer>::adopt(new HeldAnswer(std::move(flat.caps)));
			Handle badge;
			status = enter_record(BadgeKind::held, held);
			if (status == B_OK) {
				status = mint_badge(held->value, badge);
				if (status != B_OK) {
					drop_record(held->value);
				}
			}
			if (status == B_OK) {
				letter.add_cap(badge.get());
				status = send(kAnswerHeld, letter); // not taken: the badge ends, and it with that
			}
			return status;
		}
		SentHandles handles;
		for (const Ref<Cap>& cap : flat.caps) {
			status = cap ? handles.add(*cap) : B_BAD_VALUE;
			if (status != B_OK) {
				return status;
			}
		}
		for (size_t i = 0; i < handles.size(); i++) {
			letter.add_cap(handles[i]);
		}
		return send(in_words ? kAnswer : kAnswerLarge, letter);
	}

	uint64 token_;
};

} // namespace

std::unique_ptr<ReplyPath> answer_by_token(uint64 token)
{
	return std::make_unique<TokenPath>(token);
}
void forget_token(ReplyPath& path)
{
	static_cast<TokenPath&>(path).forget();
}

} // namespace BPrivate
