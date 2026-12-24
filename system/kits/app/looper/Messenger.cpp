// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BMessenger, and a target in this team (LLD-04.3 §3.1, §4.1).
#include "core.hpp"

#include <Handler.h>
#include <Looper.h>
#include <new>

namespace BPrivate {

Ref<Target> MessengerAccess::target(const BMessenger& messenger)
{
	return Ref<Target>::share(messenger.fTarget);
}
BMessenger MessengerAccess::messenger(Ref<Target> target)
{
	BMessenger m;
	m.fTarget = target.leave();
	return m;
}

Target::~Target() = default;

BHandler* LocalTarget::handler() const
{
	return token_ == kPreferredToken ? nullptr : handler_of(token_, *core_);
}
bool LocalTarget::valid() const
{
	return core_->looper.load(std::memory_order_acquire) != nullptr &&
	       (token_ == kPreferredToken || handler() != nullptr);
}
team_id LocalTarget::team() const
{
	return own_team();
}
bool LocalTarget::same(const Target& other) const
{
	const auto* const o = dynamic_cast<const LocalTarget*>(&other);
	return o != nullptr && o->core_.get() == core_.get() && o->token_ == token_;
}
uint32 LocalTarget::hash() const
{
	return uint32(core_->serial * 0x9E37'79B1U) ^ token_;
}
status_t LocalTarget::handle_to_send(kaos_handle_t& handle, bool& made) const
{
	made = true;
	return grant_badge(*core_, token_, cookie_, flags_, handle);
}
void LocalTarget::revoke() const
{
	revoke_grants(*core_, token_, cookie_, flags_, false);
}

namespace {

std::unique_ptr<BMessage> envelope(const BMessage& message, uint32 token, SendOptions&& options)
{
	auto copy = std::make_unique<BMessage>(message);
	Delivered& d = make_delivery(*copy);
	d.token = token;
	d.origin = Origin::local;
	d.is_reply = options.is_reply;
	d.back = std::move(options.back);
	d.tag = std::move(options.tag);
	d.previous = std::move(options.previous);
	return copy;
}

} // namespace

status_t LocalTarget::send(const BMessage& message, SendOptions&& options)
{
	return valid() ? core_->post(envelope(message, token_, std::move(options))) : B_BAD_PORT_ID;
}
status_t LocalTarget::ask(const BMessage& message, SendOptions&& options, BMessage& reply,
                          bigtime_t answer_timeout)
{
	if (!valid()) {
		return B_BAD_PORT_ID;
	}
	if (kDebug) {
		order_sync_send(*core_);
	}
	Asking asking;
	auto copy = envelope(message, token_, std::move(options));
	Delivered& d = *delivery_of(*copy);
	d.debt = asking.path();
	d.was_waited_for = true;
	const status_t status = core_->queue.append(copy.get());
	if (status != B_OK) { // nobody gets an answer
		d.debt = nullptr;
		asking.give_up();
		return status;
	}
	[[maybe_unused]] const BMessage* const queued = copy.release();
	return asking.wait(core_.get(), answer_timeout, reply);
}

} // namespace BPrivate

using namespace BPrivate;

constinit BMessenger be_app_messenger;

BMessenger::BMessenger(const BHandler* handler, const BLooper* looper, status_t* result)
{
	const status_t status = SetTo(handler, looper);
	if (result != nullptr) {
		*result = status;
	}
}
BMessenger::BMessenger(const BMessenger& other) noexcept
    : fTarget(Ref<BPrivate::Target>::share(other.fTarget).leave())
{
}
BMessenger::BMessenger(BMessenger&& other) noexcept : fTarget(std::exchange(other.fTarget, nullptr))
{
}
BMessenger::~BMessenger()
{
	if (fTarget != nullptr) {
		fTarget->let_go();
	}
}
BMessenger& BMessenger::operator=(const BMessenger& other) noexcept
{
	BMessenger copy(other);
	std::swap(fTarget, copy.fTarget);
	return *this;
}
BMessenger& BMessenger::operator=(BMessenger&& other) noexcept
{
	std::swap(fTarget, other.fTarget);
	return *this;
}

status_t BMessenger::SetTo(const BHandler* handler, const BLooper* looper)
{
	*this = BMessenger();
	if (handler == nullptr && looper == nullptr) {
		return B_BAD_VALUE;
	}
	if (handler != nullptr) {
		const BLooper* const its = handler->Looper();
		if (its == nullptr || (looper != nullptr && its != looper)) {
			return B_MISMATCHED_VALUES;
		}
		looper = its;
	}
	Ref<LooperCore> core = core_of(looper);
	if (!core) {
		return B_BAD_VALUE;
	}
	auto* const target = new (std::nothrow)
	    LocalTarget(std::move(core), handler == nullptr ? kPreferredToken : token_of(*handler));
	fTarget = target;
	return target == nullptr ? B_NO_MEMORY : B_OK;
}

bool BMessenger::IsValid() const
{
	return fTarget != nullptr && fTarget->valid();
}
bool BMessenger::IsTargetLocal() const
{
	return fTarget != nullptr && fTarget->local();
}
BHandler* BMessenger::Target(BLooper** looper) const
{
	const LocalTarget* const t =
	    IsTargetLocal() ? static_cast<const LocalTarget*>(fTarget) : nullptr;
	if (looper != nullptr) {
		*looper = t == nullptr ? nullptr : t->core().looper.load(std::memory_order_acquire);
	}
	return t == nullptr ? nullptr : t->handler();
}
status_t BMessenger::LockTargetWithTimeout(bigtime_t timeout) const
{
	if (!IsTargetLocal()) {
		return B_BAD_VALUE;
	}
	const auto& t = static_cast<const LocalTarget&>(*fTarget);
	const status_t status = t.core().lock(timeout, __builtin_return_address(0));
	if (status == B_OK && !t.valid()) {
		t.core().unlock();
		return B_BAD_VALUE;
	}
	return status;
}
bool BMessenger::LockTarget() const
{
	return LockTargetWithTimeout(B_INFINITE_TIMEOUT) == B_OK;
}
BMessenger BMessenger::ForScripting() const
{
	if (!IsTargetLocal()) {
		return *this;
	}
	const auto& t = static_cast<const LocalTarget&>(*fTarget);
	return MessengerAccess::messenger(t.with(t.cookie(), t.flags() | kScript));
}
void BMessenger::SetConnection(bool keep) const
{
	if (fTarget != nullptr) {
		fTarget->set_connection(keep);
	}
}
team_id BMessenger::Team() const
{
	return fTarget == nullptr ? team_id(B_BAD_TEAM_ID) : fTarget->team();
}

namespace {

status_t send(BPrivate::Target* target, const BMessage* message, const BMessenger& reply_to,
              bigtime_t timeout)
{
	if (target == nullptr) {
		return B_BAD_PORT_ID;
	}
	if (message == nullptr) {
		return B_BAD_VALUE;
	}
	try {
		SendOptions options;
		options.back = MessengerAccess::target(reply_to);
		options.timeout = timeout;
		return target->send(*message, std::move(options));
	} catch (const std::bad_alloc&) {
		return B_NO_MEMORY;
	}
}

} // namespace

status_t BMessenger::SendMessage(uint32 command, BHandler* reply_to) const
{
	BMessage message(command);
	return SendMessage(&message, reply_to);
}
status_t BMessenger::SendMessage(BMessage* message, BHandler* reply_to, bigtime_t timeout) const
{
	if (reply_to == nullptr) {
		return send(fTarget, message, be_app_messenger, timeout);
	}
	status_t status = B_OK;
	const BMessenger back(reply_to, nullptr, &status);
	return status == B_OK ? send(fTarget, message, back, timeout) : status;
}
status_t BMessenger::SendMessage(BMessage* message, const BMessenger& reply_to,
                                 bigtime_t timeout) const
{
	return send(fTarget, message, reply_to, timeout);
}
status_t BMessenger::SendMessage(uint32 command, BMessage* reply) const
{
	BMessage message(command);
	return SendMessage(&message, reply);
}
status_t BMessenger::SendMessage(BMessage* message, BMessage* reply, bigtime_t delivery_timeout,
                                 bigtime_t reply_timeout) const
{
	if (message == nullptr || reply == nullptr) {
		return B_BAD_VALUE;
	}
	if (fTarget == nullptr) {
		return B_BAD_PORT_ID;
	}
	try {
		SendOptions options;
		options.back = MessengerAccess::target(be_app_messenger);
		options.timeout = delivery_timeout;
		return fTarget->ask(*message, std::move(options), *reply, reply_timeout);
	} catch (const std::bad_alloc&) {
		return B_NO_MEMORY;
	}
}

bool BMessenger::operator==(const BMessenger& other) const
{
	return fTarget == other.fTarget ||
	       (fTarget != nullptr && other.fTarget != nullptr && fTarget->same(*other.fTarget));
}
uint32 BMessenger::HashValue() const
{
	return fTarget == nullptr ? 0 : fTarget->hash();
}
