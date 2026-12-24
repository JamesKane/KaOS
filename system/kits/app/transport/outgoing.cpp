// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "outgoing.hpp"

#include "closing.hpp"

#include <AppDefs.h>
#include <algorithm>
#include <cstring>

namespace BPrivate {

using kaos::ring::there;

namespace {

constexpr bigtime_t kDepositAgain = 5000;

// What was received and not wanted after all is closed by the letter; this says that all came.
struct Received {
	Ref<FlatBuffer> bytes;
	uint32 size = 0;
	uint32 held = 0;
	uint16 flags = 0;
	bool none = true;
	bool failed = false;
};

} // namespace

// ---- Answers ------------------------------------------------------------------------------------

status_t take_no_answer(const Sending& s)
{
	*s.reply = BMessage(B_NO_REPLY);
	Delivered& d = make_delivery(*s.reply);
	d.is_reply = true;
	d.origin = Origin::grant;
	return B_OK;
}
status_t take_answer(const Ref<FlatBuffer>& bytes, const Ref<CapSet>& caps, const Sending& s)
{
	BMessage message;
	if (const status_t status = unflatten(bytes, caps, message); status != B_OK) {
		return status == B_NO_MEMORY ? status : B_BAD_REPLY;
	}
	const FlatHeader& h = header_of(*bytes);
	Ref<Target> back = h.reply_cap != 0 ? return_address(h, *caps) : s.asked;
	Delivered& d = make_delivery(message);
	d.is_reply = true;
	d.origin = Origin::grant;
	d.back = std::move(back);
	*s.reply = std::move(message);
	return B_OK;
}
status_t bytes_of(Ref<CapSet>& caps, uint32 size, Ref<FlatBuffer>& bytes)
{
	Mapping memory;
	if (caps->caps.empty() || size % 8 != 0 || size < sizeof(FlatHeader) || size > kMaxFlatSize ||
	    map_theirs(caps->caps[0]->handle(), size, memory) != B_OK) {
		return B_BAD_REPLY;
	}
	bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(size));
	kaos::ring::UserWorld::copy(bytes->data(), memory.at(), size);
	caps->caps.erase(caps->caps.begin());
	return B_OK;
}

// ---- Opening (§4.4) -----------------------------------------------------------------------------

Outgoing::Outgoing()
    : mine_at_(shape_.send_slots, shape_.send_arena),
      theirs_at_(shape_.reply_slots, shape_.reply_arena),
      signal_(signal_create()), // before the dispatcher can find this one
      arena_(shape_.send_arena, shape_.send_slots), last_(system_time())
{
}
Outgoing::~Outgoing() = default; // the connection's badge goes: the receiver hears of it

status_t Outgoing::open(kaos_handle_t messenger, uint64 value, uint64& looper)
{
	status_t status = transport_start();
	Handle region;
	if (status == B_OK) {
		status = make_memory(mine_at_.bytes, region, mine_);
	}
	Handle bell;
	Handle own_badge;
	Handle readable;
	if (status == B_OK) {
		status = signal_ ? make_bell(signal_.get(), 1, bell) : B_NO_MEMORY;
	}
	if (status == B_OK) {
		status = mint_badge(Record::value, own_badge);
	}
	if (status == B_OK) {
		status = copy_with(region.get(), kReadOnlyGrant, readable);
	}
	if (status != B_OK) {
		return status;
	}
	using Send = kaos::ring::Producer<World>;
	using Reply = kaos::ring::Consumer<World>;
	(void)Send::format(mine_.at(), mine_at_.producer, kSlotSize, shape_.send_slots, kSendFormat);
	(void)Reply::format(mine_.at(mine_at_.consumer), Region::kConsumerPart);
	Letter letter;
	letter.add(kWireVersion);
	letter.add(uint64{shape_.reply_slots} << 32 | shape_.send_slots);
	letter.add(uint64{shape_.reply_arena} << 32 | shape_.send_arena);
	letter.add_cap(readable.get());
	letter.add_cap(bell.get());
	letter.add_cap(own_badge.get());
	const Called called = call(messenger, kConnect, letter, call_deadline(kForEver));
	status = status_of(called);
	if (status != B_OK) {
		return status;
	}
	if (letter.count != 5 || letter.caps != 3) {
		return B_BAD_VALUE;
	}
	looper = letter.words[0];
	const auto route = uint32(letter.words[1]);
	const Handle theirs = letter.take(0);
	bell_ = letter.take(1);
	badge_ = letter.take(2);
	status = map_theirs(theirs.get(), theirs_at_.bytes, theirs_);
	if (status != B_OK) {
		return status;
	}
	send_ = Send::attach(mine_.at(), mine_at_.producer, theirs_.at(theirs_at_.consumer),
	                     Region::kConsumerPart, kSlotSize, kSendFormat);
	replies_ = Reply::attach(mine_.at(mine_at_.consumer), Region::kConsumerPart, theirs_.at(),
	                         theirs_at_.producer, kSlotSize, kReplyFormat);
	if (!send_ || !replies_ || there(replies_).slot_count() != shape_.reply_slots) {
		return B_BAD_VALUE;
	}
	routes_[value] = {.number = route, .used = ++uses_};
	return B_OK;
}

// ---- Line's -------------------------------------------------------------------------------------

bool Outgoing::dead()
{
	return ended() ||
	       World::load(theirs_.at(theirs_at_.state), kaos::sync::Order::acquire) >= uint64{kClosed};
}
bool Outgoing::fits(const Waiter& w)
{
	const uint64 space = there(send_).space();
	if (there(send_).broken()) {
		end();
		return false;
	}
	arena_.released(published_, shape_.send_slots - space);
	space_seen_ = space;
	return space > pending_.size() && arena_.place(w.size).has_value() &&
	       (!w.asks || outstanding_ < shape_.reply_slots);
}
bool Outgoing::prepare_space()
{
	// More than fits() saw, not more than there is now. All of it: he waits for answers alone.
	auto& ring = there(send_);
	return space_seen_ >= ring.slot_count() ||
	       ring.prepare_wait(space_seen_ + 1) == kaos::ring::Wait::sleep;
}
bool Outgoing::prepare(bool space)
{
	const bool nothing = there(replies_).prepare_wait(1) == kaos::ring::Wait::sleep;
	return (!space || prepare_space()) && nothing;
}
void Outgoing::unprepare()
{
	there(replies_).end_wait();
	there(send_).end_wait();
}
void Outgoing::answers()
{
	auto& ring = there(replies_);
	while (!ended_.load(std::memory_order_acquire) && ring.ready() != 0) {
		ReplySlotWire slot{};
		ring.get(0, &slot);
		const bool large = (slot.flags & kSlotLarge) != 0;
		const bool held = (slot.flags & kSlotHeld) != 0;
		const bool answer = slot.kind == kSlotAnswer;
		const bool good =
		    slot.reserved0 == 0 && slot.reserved1 == 0 && outstanding_ != 0 &&
		    (answer ? (uint32{slot.flags} & ~uint32{kSlotLarge | kSlotHeld}) == 0 &&
			              (held || !large) && slot.size % 8 == 0 && slot.offset % 8 == 0 &&
			              slot.size >= sizeof(FlatHeader) && slot.size <= kMaxFlatSize &&
			              (large || uint64{slot.offset} + slot.size <= shape_.reply_arena)
			        : slot.kind == kSlotNoAnswer && slot.flags == 0);
		if (!good) {
			report("a connection to another team is closed: an answer that cannot be");
			end();
			return;
		}
		if (Waiter* const w = line_.asker(slot.reply_id); w != nullptr) {
			auto& r = *static_cast<Received*>(w->answer);
			r.none = !answer;
			r.size = slot.size;
			r.flags = slot.flags;
			r.held = held ? slot.held : 0;
			if (answer && !large) {
				try {
					r.bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(slot.size));
					World::copy(r.bytes->data(), theirs_.at(theirs_at_.arena + slot.offset),
					            slot.size);
				} catch (const std::bad_alloc&) {
					r.failed = true;
				}
			}
			line_.serve(*this, *w);
		} else if (held) {
			try {
				unwanted_.push_back(slot.held);
			} // NOLINTNEXTLINE(bugprone-empty-catch): then it stays there until the connection ends
			catch (const std::bad_alloc&) {
			}
		}
		outstanding_--;
		last_ = system_time();
		if (ring.release(1)) {
			BPrivate::ring(bell_);
		}
	}
	if (ring.broken()) {
		end();
	}
}

// ---- Before the ring ----------------------------------------------------------------------------

uint32 Outgoing::next_number(uint32& counter)
{
	counter += counter == UINT32_MAX ? 2 : 1;
	return counter;
}
status_t Outgoing::put_down(uint32 number, const std::vector<kaos_handle_t>& handles,
                            Deadline until)
{
	for (size_t at = 0; at < handles.size();) {
		Letter letter;
		letter.add(number);
		const size_t end = std::min(handles.size(), at + kCallCaps);
		for (size_t i = at; i < end; i++) {
			letter.add_cap(handles[i]);
		}
		const status_t status = status_of(
		    call(badge_.get(), kDeposit, letter, call_deadline(until), until == kNotAtAll));
		if (status == B_WOULD_BLOCK && until != kNotAtAll) {
			if (until != kForEver && now_ns() + ns_of(kDepositAgain) >= until) {
				drop_deposit(number);
				return B_TIMED_OUT;
			}
			(void)snooze(kDepositAgain);
			continue;
		}
		if (status != B_OK) {
			if (at != 0) {
				drop_deposit(number);
			}
			return status == B_BAD_PORT_ID ? kAnotherWay : status;
		}
		at = end;
	}
	return B_OK;
}
void Outgoing::drop_deposit(uint32 number)
{
	Letter letter;
	letter.add(uint64{kDepositDrop} << 32 | number);
	(void)call(badge_.get(), kDeposit, letter, call_deadline(kForEver));
}
status_t Outgoing::need_route(kaos_handle_t messenger, uint64 value, uint32& route, Deadline until)
{
	{
		const BenaphoreGuard hold(lock_);
		if (const auto known = routes_.find(value); known != routes_.end()) {
			known->second.used = ++uses_;
			route = known->second.number;
			return B_OK;
		}
	}
	Letter letter;
	letter.add_cap(badge_.get());
	const Called called = call(messenger, kJoin, letter, call_deadline(until));
	const status_t status = status_of(called);
	if (status != B_OK || letter.count != 2) {
		return called.ok() && called.tag == kNotFound ? kAnotherWay
		       : status == B_OK                       ? status_t(B_BAD_VALUE)
		                                              : status;
	}
	const BenaphoreGuard hold(lock_);
	if (routes_.size() >=
	    kMaxRoutes - 64) { // the receiver gives a number again once it has the end
		const auto oldest =
		    std::ranges::min_element(routes_, {}, [](const auto& r) { return r.second.used; });
		pend(kSlotEndRoute, oldest->second.number);
		routes_.erase(oldest);
	}
	const auto [known, fresh] =
	    routes_.try_emplace(value, Route{.number = uint32(letter.words[1]), .used = ++uses_});
	if (!fresh) { // another thread was there first
		pend(kSlotEndRoute, uint32(letter.words[1]));
	}
	route = known->second.number;
	return B_OK;
}
status_t Outgoing::need_address(const Ref<Target>& back, uint32& number, Deadline until)
{
	const auto find = [&] {
		const auto known = std::ranges::find_if(addresses_, [&](const Address& a) {
			return a.target.get() == back.get() || a.target->same(*back);
		});
		if (known != addresses_.end()) {
			known->used = ++uses_;
			number = known->number;
		}
		return known != addresses_.end();
	};
	{
		const BenaphoreGuard hold(lock_);
		if (find()) {
			return B_OK;
		}
	}
	SentHandles handles;
	if (handles.add(*back) != B_OK) {
		number = 0; // it has gone: then there is nowhere to answer
		return B_OK;
	}
	uint32 mine = 0;
	{
		const BenaphoreGuard hold(lock_);
		addresses_.reserve(addresses_.size() + 1);
		mine = next_number(deposits_);
	}
	if (const status_t status = put_down(mine, {handles[0]}, until); status != B_OK) {
		return status;
	}
	bool too_late = false;
	{
		const BenaphoreGuard hold(lock_);
		too_late = find();
		if (!too_late) {
			if (addresses_.size() >= kMaxAddresses) {
				const auto oldest = std::ranges::min_element(addresses_, {}, &Address::used);
				pend(kSlotEndAddress, oldest->number);
				*oldest = {.target = back, .number = mine, .used = ++uses_};
			} else {
				addresses_.push_back({.target = back, .number = mine, .used = ++uses_});
			}
			number = mine;
		}
	}
	if (too_late) {
		drop_deposit(mine);
	}
	return B_OK;
}
// Everything but the route and the number, which are written when it goes.
status_t Outgoing::prepare(const Sending& s, const FlatPlan& plan, Prepared& p)
{
	const bool large = plan.size > shape_.send_piece();
	if (!large && plan.caps == 0) {
		return B_OK;
	}
	DeliveryOut out;
	out.flags = s.flags;
	status_t status = flatten(s.message, out, p.flat);
	if (status != B_OK) {
		return status;
	}
	SentHandles handles;
	std::vector<kaos_handle_t> all;
	all.reserve(p.flat.caps.size() + 1);
	Handle readable;
	if (large) {
		status = make_memory(plan.size, p.memory, p.mapping);
		if (status == B_OK) {
			std::memcpy(p.mapping.at(), p.flat.bytes->data(), plan.size);
			status = copy_with(p.memory.get(), kReadOnlyGrant, readable);
		}
		if (status != B_OK) {
			return B_NO_MEMORY;
		}
		all.push_back(readable.get());
	}
	for (const Ref<Cap>& cap : p.flat.caps) {
		status = cap ? handles.add(*cap) : status_t(B_BAD_VALUE);
		if (status != B_OK) {
			return status;
		}
	}
	for (size_t i = 0; i < handles.size(); i++) {
		all.push_back(handles[i]);
	}
	{
		const BenaphoreGuard hold(lock_);
		p.deposit = next_number(deposits_);
	}
	status = put_down(p.deposit, all, s.until);
	if (status != B_OK) {
		p.deposit = 0;
	}
	return status;
}

// ---- Into the ring (§4.5) -----------------------------------------------------------------------

void Outgoing::pend(SendKind kind, uint32 number)
{
	SendSlot slot{};
	slot.kind = kind;
	slot.value = number;
	pending_.push_back(slot);
}
status_t Outgoing::publish(SendSlot& slot, uint32 bytes)
{
	auto& ring = there(send_);
	arena_.take(published_++, bytes);
	ring.put(0, &slot);
	if (ring.publish(1)) {
		BPrivate::ring(bell_);
	}
	last_ = system_time();
	const std::byte* const state = theirs_.at(theirs_at_.state);
	const std::byte* const head = theirs_.at(theirs_at_.consumer + kaos::ring::layout::head);
	Fate fate = fate_of<World>(state, head, published_);
	for (const uint64 late = fate == Fate::undecided ? now_ns() + ns_of(kSecond) : 0;
	     fate == Fate::undecided && now_ns() < late;
	     fate = fate_of<World>(state, head, published_)) {
		(void)snooze(20);
	}
	switch (fate) {
	case Fate::taken:
		return B_OK;
	case Fate::again:
		end();
		return kAnotherWay;
	default:
		end();
		return B_BAD_PORT_ID;
	}
}
void Outgoing::flush()
{
	while (!pending_.empty() && !ended() && there(send_).space() != 0) {
		SendSlot slot = pending_.front();
		pending_.erase(pending_.begin());
		if (publish(slot, 0) != B_OK) {
			return;
		}
	}
}

status_t Outgoing::send(kaos_handle_t messenger, uint64 value, Sending& s)
{
	const MessageData* const data = MessageAccess::data(s.message);
	FlatPlan plan;
	status_t status = plan_flat(data, {}, true, plan);
	if (status != B_OK) {
		return status;
	}
	const bool large = plan.size > shape_.send_piece();
	Prepared p;
	uint32 route = 0;
	uint32 address = 0;
	if (ended()) {
		return kAnotherWay;
	}
	Waiter place;
	place.for_space = true;
	place.asks = s.asks;
	place.size = large ? 0 : plan.size;
	if (s.until == kNotAtAll) { // who does not wait makes nothing for a ring that is full
		lock();
		answers();
		const bool room = dead() || (!line_.wanted() && fits(place));
		unlock();
		if (!room) {
			return B_WOULD_BLOCK;
		}
	}
	status = prepare(s, plan, p);
	if (status != B_OK) {
		return status;
	}
	const auto leave = [&](status_t with) {
		if (p.deposit != 0 && with != kAnotherWay) {
			drop_deposit(p.deposit);
		}
		return with;
	};
	const Ref<Target> back = s.back && s.back->valid() ? s.back : Ref<Target>();
	for (;;) {
		status = need_route(messenger, value, route, s.until);
		if (status == B_OK && back) {
			status = need_address(back, address, s.until);
		}
		if (status != B_OK) {
			return leave(status);
		}
		lock();
		if (!dead()) {
			flush();
		}
		if (dead()) {
			unlock();
			return kAnotherWay;
		}
		answers();
		if (line_.wanted() || !fits(place)) {
			if (s.until == kNotAtAll) {
				unlock();
				return leave(B_WOULD_BLOCK);
			}
			const WaitEnd end = line_.wait(*this, place, s.until);
			if (end != WaitEnd::done) {
				unlock();
				return end == WaitEnd::dead ? kAnotherWay : leave(B_TIMED_OUT);
			}
			place.done = false;
		}
		// Somebody may have ended them while this thread waited.
		const auto known = routes_.find(value);
		const bool still = address == 0 || std::ranges::any_of(addresses_, [&](const Address& a) {
			                   return a.number == address;
		                   });
		if (known != routes_.end() && known->second.number == route && still) {
			break;
		}
		line_.look(*this);
		unlock();
	}
	// The lock is held, and there is room.
	flush();
	uint32 id = 0;
	DeliveryOut out;
	out.flags = s.flags | (s.asks ? kReplyWanted : 0);
	out.route = route;
	if (s.asks) {
		out.reply_id = id = next_number(questions_);
	}
	SendSlot slot{};
	slot.kind = kSlotMessage;
	slot.size = plan.size;
	slot.deposit = p.deposit;
	slot.address = address;
	if (large) {
		slot.flags = kSlotLarge;
	} else {
		slot.offset = arena_.place(plan.size).value_or(0);
	}
	std::byte* const arena = mine_.at(mine_at_.arena + slot.offset);
	if (p.flat.bytes) {
		std::byte* const to = large ? p.mapping.at() : arena;
		if (!large) {
			std::memcpy(to, p.flat.bytes->data(), plan.size);
		}
		auto& h = *reinterpret_cast<FlatHeader*>(to);
		h.flags = out.flags;
		h.route = out.route;
		h.reply_id = out.reply_id;
	} else {
		std::vector<Ref<Cap>> none;
		(void)write_flat(data, s.message.what, out, plan, arena, &none);
	}
	status = ended() ? kAnotherWay : publish(slot, large ? 0 : plan.size);
	if (status == B_OK && s.asks) {
		outstanding_++;
		// Nobody looks before this thread is in the line: the answer may be there already. The line
		// then looks for the next one too, who may have room.
		status = wait_for_answer(s, id); // lets go of the lock
	} else {
		if (status == B_OK) {
			line_.look(*this);
		}
		unlock();
	}
	return status;
}

status_t Outgoing::wait_for_answer(Sending& s, uint32 id)
{
	Received r;
	Waiter w;
	w.id = id;
	w.answer = &r;
	const WaitEnd end = line_.wait(*this, w, s.answer_until);
	std::vector<uint32> unwanted;
	unwanted.swap(unwanted_);
	unlock();
	for (const uint32 number : unwanted) {
		Letter letter;
		letter.add(number);
		letter.add(kDropHeld);
		(void)call(badge_.get(), kFetch, letter, call_deadline(kForEver));
	}
	if (end == WaitEnd::late) {
		return B_TIMED_OUT;
	}
	if (end == WaitEnd::dead || r.none) {
		return take_no_answer(s);
	}
	auto caps = Ref<CapSet>::adopt(new CapSet);
	if (r.held != 0) {
		const status_t status = fetch_all(badge_.get(), r.held, *caps);
		if (status != B_OK) {
			return status == B_BAD_PORT_ID ? take_no_answer(s) : status;
		}
	}
	if ((r.flags & kSlotLarge) != 0) {
		if (const status_t status = bytes_of(caps, r.size, r.bytes); status != B_OK) {
			return status;
		}
	}
	return r.failed ? B_NO_MEMORY : take_answer(r.bytes, caps, s);
}

// ---- The end (§4.9, §4.10) ----------------------------------------------------------------------

void Outgoing::end()
{
	ended_.store(true, std::memory_order_release);
	signal_raise(signal_.get(), 1); // whoever reads for all wakes, and the others by it
}
void Outgoing::end_route(uint64 value)
{
	const BenaphoreGuard hold(lock_);
	const auto known = routes_.find(value);
	if (known == routes_.end()) {
		return;
	}
	const uint32 number = known->second.number;
	routes_.erase(known);
	if (dead()) {
		return;
	}
	try {
		pend(kSlotEndRoute, number);
		flush();
	} // NOLINTNEXTLINE(bugprone-empty-catch): it ends with the connection
	catch (const std::bad_alloc&) {
	}
}
void Outgoing::gone()
{
	peer_gone_.store(true, std::memory_order_release);
	signal_raise(signal_.get(), 1);
	drop_record(Record::value);
}
bool Outgoing::close_if_idle(bigtime_t now)
{
	if (benaphore_lock_etc(&lock_, B_RELATIVE_TIMEOUT, 0) != B_OK) {
		return false; // it is in use
	}
	const bool idle = !ended() && now - last_ >= kIdleTime && outstanding_ == 0 && line_.empty() &&
	                  there(send_).space() == shape_.send_slots;
	if (idle) {
		end();
	}
	benaphore_unlock(&lock_);
	return idle;
}

status_t fetch_all(kaos_handle_t from, uint32 number, CapSet& caps)
{
	for (;;) {
		Letter letter;
		letter.add(number);
		letter.add(caps.caps.size());
		const status_t status = status_of(call(from, kFetch, letter, call_deadline(kForEver)));
		if (status != B_OK) {
			return status;
		}
		if (letter.plain() != 1 || letter.caps == 0 || caps.caps.size() > kMaxCaps + 1) {
			return B_BAD_REPLY;
		}
		for (uint32 i = 0; i < letter.caps; i++) {
			caps.caps.push_back(received_cap(letter.take(i)));
		}
		if (letter.words[0] == 0) {
			return B_OK;
		}
	}
}

} // namespace BPrivate
