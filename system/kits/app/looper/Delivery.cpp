// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Where a message came from and who waits for its answer: BMessage's calls about that, and the
// path of an answer within the team (LLD-04.3 §3.2, §3.4; LLD-04.1 §4.5).
#include "core.hpp"

#include <AppDefs.h>
#include <Handler.h>
#include <new>

namespace BPrivate {

ReplySlot::~ReplySlot()
{
	delete reply;
}
ReplyPath::~ReplyPath() = default;
RunnerTag::~RunnerTag() = default;

namespace {

uint32 load(const uint32& word)
{
	return __atomic_load_n(&word, __ATOMIC_ACQUIRE);
}
bool change(uint32& word, uint32 from, SlotState to)
{
	return __atomic_compare_exchange_n(&word, &from, with_state(from, to), false, __ATOMIC_ACQ_REL,
	                                   __ATOMIC_ACQUIRE);
}

// To a thread of this team that waits, or did.
class SlotPath final : public ReplyPath
{
  public:
	SlotPath(Ref<ReplySlot> slot, uint32 waiting) : slot_(std::move(slot)), waiting_(waiting) {}

	status_t answer(BMessage&& reply) override
	{
		auto* const own = new (std::nothrow) BMessage(std::move(reply));
		if (own == nullptr) {
			return B_NO_MEMORY;
		}
		uint32& word = slot_->word;
		if (!change(word, waiting_, kFilling) &&
		    !change(word, with_state(waiting_, kDetached), kFilling)) {
			delete own; // nobody waits any more, or he has been told that it is of no use
			return B_OK;
		}
		slot_->reply = own;
		__atomic_store_n(&word, with_state(waiting_, kAnswered), __ATOMIC_RELEASE);
		word_wake_all(&word);
		return B_OK;
	}
	void let_out() override
	{
		if (!kLooperFlaws.keeps_waiting) {
			(void)change(slot_->word, waiting_, kDetached);
		}
	}

  private:
	Ref<ReplySlot> slot_;
	uint32 waiting_; // (serial, kWaiting)
};

} // namespace

// ---- Asking -------------------------------------------------------------------------------------

Asking::Asking()
{
	static thread_local Ref<ReplySlot> t_slot;
	if (!t_slot) {
		t_slot = Ref<ReplySlot>::adopt(new ReplySlot);
	}
	slot_ = t_slot;
	waiting_ = with_state(load(slot_->word) + kSlotStates + 1, kWaiting);
	__atomic_store_n(&slot_->word, waiting_, __ATOMIC_RELEASE);
}
std::unique_ptr<ReplyPath> Asking::path() const
{
	return std::make_unique<SlotPath>(slot_, waiting_);
}
void Asking::give_up()
{
	__atomic_store_n(&slot_->word, with_state(waiting_, kIdle), __ATOMIC_RELEASE);
}
status_t Asking::wait(LooperCore* of, bigtime_t timeout, BMessage& reply)
{
	const Deadline deadline = deadline_in(timeout);
	uint32& word = slot_->word;
	std::optional<Waiting> record;
	if (of != nullptr) {
		record.emplace(WaitKind::reply, *of, deadline == kForEver, &word, waiting_);
	}
	for (;;) {
		const uint32 now = load(word);
		switch (slot_state(now)) {
		case kAnswered:
			reply = std::move(*slot_->reply);
			delete std::exchange(slot_->reply, nullptr);
			give_up();
			return B_OK;
		case kDeadlock:
			give_up();
			return B_WOULD_DEADLOCK;
		case kFilling: // two instructions more
			(void)word_wait(&word, now, kForEver);
			break;
		default:
			if (!word_wait(&word, now, deadline) && change(word, now, kIdle)) {
				return B_TIMED_OUT;
			}
		}
	}
}

// ---- Deliveries ---------------------------------------------------------------------------------

Delivered::~Delivered()
{
	if (debt != nullptr) {
		(void)debt->answer(BMessage(B_NO_REPLY));
	}
}
std::unique_ptr<Delivery> Delivered::copy() const
{
	auto to = std::make_unique<Delivered>();
	to->token = token;
	to->grant = grant;
	to->cookie = cookie;
	to->origin = origin;
	to->is_reply = is_reply;
	to->was_waited_for = was_waited_for;
	to->dropped = dropped;
	to->back = back;
	if (kLooperFlaws.debt_copied) {
		to->debt = std::move(const_cast<Delivered*>(this)->debt);
	}
	to->previous = previous == nullptr ? nullptr : std::make_unique<BMessage>(*previous);
	return to;
}
Delivered* delivery_of(const BMessage& message)
{
	const MessageData* const data = MessageAccess::data(message);
	return data == nullptr ? nullptr : static_cast<Delivered*>(data->delivery.get());
}
Delivered& make_delivery(BMessage& message)
{
	MessageData*& data = MessageAccess::data(message);
	if (data == nullptr) {
		data = new MessageData;
	}
	auto fresh = std::make_unique<Delivered>();
	Delivered& d = *fresh;
	data->delivery = std::move(fresh);
	return d;
}

} // namespace BPrivate

using namespace BPrivate;

bool BMessage::WasDelivered() const
{
	return delivery_of(*this) != nullptr;
}
bool BMessage::IsReply() const
{
	const Delivered* const d = delivery_of(*this);
	return d != nullptr && d->is_reply;
}
bool BMessage::IsSourceWaiting() const
{
	const Delivered* const d = delivery_of(*this);
	return d != nullptr && d->debt != nullptr;
}
bool BMessage::IsSourceRemote() const
{
	const Delivered* const d = delivery_of(*this);
	return d != nullptr && d->origin == Origin::grant;
}
BMessenger BMessage::ReturnAddress() const
{
	const Delivered* const d = delivery_of(*this);
	return d == nullptr ? BMessenger() : MessengerAccess::messenger(d->back);
}
const BMessage* BMessage::Previous() const
{
	const Delivered* const d = delivery_of(*this);
	return d == nullptr ? nullptr : d->previous.get();
}
bool BMessage::WasDropped() const
{
	const Delivered* const d = delivery_of(*this);
	return d != nullptr && d->dropped;
}
BPoint BMessage::DropPoint(BPoint* offset) const
{
	if (offset != nullptr) {
		*offset = GetPoint("_drop_offset_", BPoint());
	}
	return GetPoint("_drop_point_", BPoint());
}

namespace {

// `answer` == null: nobody is asked for one.
status_t reply_to(BMessage& message, BMessage* reply, Ref<Target> back, bigtime_t timeout,
                  BMessage* answer, bigtime_t answer_timeout)
{
	Delivered* const d = delivery_of(message);
	if (d == nullptr) {
		return B_BAD_REPLY;
	}
	if (reply == nullptr) {
		return B_BAD_VALUE;
	}
	if (d->was_waited_for && d->debt == nullptr) {
		return B_DUPLICATE_REPLY;
	}
	try {
		if (d->debt == nullptr) { // to where the sender said, with what is answered
			if (!d->back) {
				return B_BAD_REPLY;
			}
			SendOptions options;
			options.back = std::move(back);
			options.is_reply = true;
			options.timeout = timeout;
			options.previous = std::make_unique<BMessage>(message);
			return answer == nullptr
			           ? d->back->send(*reply, std::move(options))
					   : d->back->ask(*reply, std::move(options), *answer, answer_timeout);
		}
		BMessage copy(*reply);
		Delivered& r = make_delivery(copy);
		r.is_reply = true;
		r.origin = d->origin;
		r.back = std::move(back);
		if (answer == nullptr) {
			const status_t status = d->debt->answer(std::move(copy));
			d->debt = nullptr;
			return status;
		}
		Asking asking;
		r.debt = asking.path();
		r.was_waited_for = true;
		const status_t status = d->debt->answer(std::move(copy));
		d->debt = nullptr;
		if (status != B_OK) {
			asking.give_up();
			return status;
		}
		return asking.wait(nullptr, answer_timeout, *answer);
	} catch (const std::bad_alloc&) {
		return B_NO_MEMORY;
	}
}

} // namespace

status_t BMessage::SendReply(uint32 command, BHandler* reply_to_)
{
	BMessage reply(command);
	return SendReply(&reply, reply_to_);
}
status_t BMessage::SendReply(BMessage* reply, BHandler* reply_to_, bigtime_t timeout)
{
	return SendReply(reply, reply_to_ == nullptr ? be_app_messenger : BMessenger(reply_to_),
	                 timeout);
}
status_t BMessage::SendReply(BMessage* reply, const BMessenger& reply_to_, bigtime_t timeout)
{
	return reply_to(*this, reply, MessengerAccess::target(reply_to_), timeout, nullptr, 0);
}
status_t BMessage::SendReply(uint32 command, BMessage* reply_to_reply)
{
	BMessage reply(command);
	return SendReply(&reply, reply_to_reply);
}
status_t BMessage::SendReply(BMessage* reply, BMessage* reply_to_reply, bigtime_t send_timeout,
                             bigtime_t reply_timeout)
{
	if (reply_to_reply == nullptr) {
		return B_BAD_VALUE;
	}
	return reply_to(*this, reply, MessengerAccess::target(be_app_messenger), send_timeout,
	                reply_to_reply, reply_timeout);
}

// ---- Messengers in a message --------------------------------------------------------------------

namespace {

template <class F> status_t with_data(BMessage& message, F&& f)
{
	try {
		MessageData*& data = MessageAccess::data(message);
		if (data == nullptr) {
			data = new MessageData;
		}
		return f(*data);
	} catch (const std::bad_alloc&) {
		return B_NO_MEMORY;
	}
}
const uint32 kNone = kNoCap;
const Item kMessengerItem{reinterpret_cast<const std::byte*>(&kNone), sizeof kNone};

} // namespace

status_t BMessage::AddMessenger(const char* name, BMessenger messenger)
{
	if (name == nullptr) {
		return B_BAD_VALUE;
	}
	return with_data(*this, [&](MessageData& data) {
		return data.add(name, B_MESSENGER_TYPE, true, kMessengerItem,
		                MessengerAccess::target(messenger));
	});
}
status_t BMessage::ReplaceMessenger(const char* name, int32 index, BMessenger messenger)
{
	if (name == nullptr) {
		return B_BAD_VALUE;
	}
	return with_data(*this, [&](MessageData& data) {
		return data.replace(name, B_MESSENGER_TYPE, index, kMessengerItem,
		                    MessengerAccess::target(messenger));
	});
}
status_t BMessage::ReplaceMessenger(const char* name, BMessenger messenger)
{
	return ReplaceMessenger(name, 0, std::move(messenger));
}
status_t BMessage::FindMessenger(const char* name, int32 index, BMessenger* messenger) const
{
	const Field* field = nullptr;
	const MessageData* const data = fData;
	status_t status = name == nullptr ? B_BAD_VALUE : B_NAME_NOT_FOUND;
	if (name != nullptr && data != nullptr) {
		status = data->look(name, B_MESSENGER_TYPE, index, field);
	}
	if (messenger == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	*messenger = BMessenger();
	if (status == B_OK) {
		const Ref<Cap> cap = data->cap(*field, uint32(index));
		if (auto* const target = dynamic_cast<Target*>(cap.get())) {
			*messenger = MessengerAccess::messenger(Ref<Target>::share(target));
		}
	}
	return status;
}
status_t BMessage::FindMessenger(const char* name, BMessenger* messenger) const
{
	return FindMessenger(name, 0, messenger);
}
bool BMessage::HasMessenger(const char* name, int32 index) const
{
	return HasData(name, B_MESSENGER_TYPE, index);
}
