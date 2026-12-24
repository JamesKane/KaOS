// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Grants: what the team means by a badge that it gave away, and what that lets through (LLD-04.3
// §3.3, §4.2). The badge says it, never the message.
#include "team.hpp"

#include <AppDefs.h>
#include <Handler.h>
#include <cstdio>
#include <kaos/abi/calls.h>
#include <kaos/abi/syscall.h>
#include <unordered_map>

namespace BPrivate {

namespace {

struct Key {
	uint64 looper;
	uint64 cookie;
	uint32 token;
	uint32 flags;
	bool operator==(const Key&) const = default;
};
struct KeyHash {
	size_t operator()(const Key& k) const
	{
		return size_t((k.looper * 0x9E37'79B9'7F4A'7C15 ^ k.cookie) * 0xC2B2'AE3D'27D4'EB4F ^
		              (uint64{k.token} << 32 | k.flags));
	}
};
struct Grant {
	Ref<LooperCore> core; // null: free
	Key key{};
	uint32 generation = 1;
	uint32 sessions = 0; // badges minted and not yet reported gone, and routes
};
struct Grants {
	benaphore lock = BENAPHORE_INITIALIZER;
	std::vector<Grant> all;
	std::vector<uint32> free;
	std::unordered_map<Key, uint32, KeyHash> of;

	uint64 value(uint32 index) const
	{
		return BadgeValue::make(BadgeKind::messenger, index, all[index].generation);
	}
	Grant* find(uint64 value)
	{
		const BadgeValue v(value);
		return v.kind == BadgeKind::messenger && v.index < all.size() && all[v.index].core &&
		               all[v.index].generation == v.generation
		           ? &all[v.index]
				   : nullptr;
	}
	// The caller lets go of the core outside the lock.
	Ref<LooperCore> end(uint32 index)
	{
		Grant& g = all[index];
		of.erase(g.key);
		g.generation += g.generation == UINT32_MAX ? 2 : 1;
		g.sessions = 0;
		free.push_back(index);
		return std::exchange(g.core, {});
	}
};
Grants& grants() // never destroyed: threads may run to the end of the team
{
	static auto* const all = new Grants;
	return *all;
}

} // namespace

bool grant_of(uint64 value, GrantView& grant)
{
	Grants& all = grants();
	const BenaphoreGuard hold(all.lock);
	const Grant* const g = all.find(value);
	if (g == nullptr) {
		return false;
	}
	grant = {.core = g->core,
	         .token = g->key.token,
	         .cookie = g->key.cookie,
	         .flags = g->key.flags,
	         .index = BadgeValue(value).index};
	return true;
}
bool hold_grant(uint64 value)
{
	Grants& all = grants();
	const BenaphoreGuard hold(all.lock);
	Grant* const g = all.find(value);
	if (g != nullptr) {
		g->sessions++;
	}
	return g != nullptr;
}
void leave_grant(uint64 value)
{
	Grants& all = grants();
	Ref<LooperCore> core;
	Key key{};
	{
		const BenaphoreGuard hold(all.lock);
		Grant* const g = all.find(value);
		if (g == nullptr || --g->sessions != 0) {
			return;
		}
		key = g->key;
		core = all.end(BadgeValue(value).index);
	}
	if ((key.flags & kTell) != 0) {
		auto gone = std::make_unique<BMessage>(kGrantGone);
		(void)gone->AddInt64("cookie", int64(key.cookie));
		Delivered& d = make_delivery(*gone);
		d.token = key.token;
		d.origin = Origin::system;
		(void)core->post(std::move(gone));
	}
}
uint32 count_grants()
{
	Grants& all = grants();
	const BenaphoreGuard hold(all.lock);
	return uint32(all.of.size());
}

status_t grant_badge(LooperCore& core, uint32 token, uint64 cookie, uint32 flags,
                     kaos_handle_t& badge)
{
	if (const status_t status = transport_start(); status != B_OK) {
		return status;
	}
	const Key key{.looper = core.serial, .cookie = cookie, .token = token, .flags = flags};
	Grants& all = grants();
	const BenaphoreGuard hold(all.lock);
	if (core.looper.load(std::memory_order_acquire) == nullptr) {
		return B_BAD_VALUE;
	}
	uint32 index = 0;
	const auto known = all.of.find(key);
	if (known != all.of.end()) {
		index = known->second;
	} else {
		if (all.free.empty()) {
			if (all.all.size() >= kMaxGrants) {
				return B_NO_MEMORY;
			}
			all.free.reserve(all.all.size() + 1);
			all.all.emplace_back();
			all.free.push_back(uint32(all.all.size() - 1));
		}
		index = all.free.back();
		all.of.emplace(key, index);
		all.free.pop_back();
		all.all[index].core = Ref<LooperCore>::share(&core);
		all.all[index].key = key;
	}
	Handle made;
	const status_t status = mint_badge(all.value(index), made);
	if (status != B_OK) {
		if (all.all[index].sessions == 0) {
			(void)all.end(index); // the caller has the core too
		}
		return status;
	}
	all.all[index].sessions++;
	badge = made.leave();
	return B_OK;
}

void revoke_grants(LooperCore& core, uint32 token, uint64 cookie, uint32 flags, bool all_of_it)
{
	Grants& all = grants();
	const BenaphoreGuard hold(all.lock);
	for (uint32 i = 0; i < all.all.size(); i++) {
		const Grant& g = all.all[i];
		if (g.core.get() == &core &&
		    (all_of_it ||
		     (g.key.token == token && g.key.cookie == cookie && g.key.flags == flags))) {
			revoke_badges(all.value(i));
			(void)all.end(i);
		}
	}
}

// ---- What a grant lets through (§4.2) -----------------------------------------------------------

bool is_command(const BMessage& message)
{
	switch (message.what) {
	case B_SET_PROPERTY:
	case B_GET_PROPERTY:
	case B_CREATE_PROPERTY:
	case B_DELETE_PROPERTY:
	case B_COUNT_PROPERTIES:
	case B_EXECUTE_PROPERTY:
	case B_GET_SUPPORTED_SUITES:
	case B_CUT:
	case B_COPY:
	case B_PASTE:
	case B_SELECT_ALL:
	case B_UNDO:
	case B_REDO:
		return true;
	case B_REFS_RECEIVED:
	case '_OBS': // watching, and its end
	case '_OBE':
		break;
	default:
		if (message.what >> 24 == '_' &&
		    !(kTransportFlaws.keys_allowed && message.what == B_KEY_DOWN)) {
			return true;
		}
	}
	const MessageData* const data = MessageAccess::data(message);
	return message.HasMessage("specifiers") || (data != nullptr && data->specifier >= 0);
}

Delivered& mark_arrival(BMessage& message, const GrantView& grant, Ref<Target> back, uint32 size)
{
	const MessageData* const data = MessageAccess::data(message);
	const FlatHeader& h = *reinterpret_cast<const FlatHeader*>(data->base);
	const uint32 flags = h.flags;
	Delivered& d = make_delivery(message);
	d.token = grant.token;
	if (int32 said = 0;
	    kTransportFlaws.token_trusted && message.FindInt32("token", &said) == B_OK) {
		d.token = uint32(said);
	}
	d.grant = grant.index;
	d.cookie = grant.cookie;
	d.origin = Origin::grant;
	d.is_reply = (flags & kIsReply) != 0;
	d.by_script = (grant.flags & kScript) != 0;
	d.dropped = (flags & kWasDropped) != 0;
	d.counted = true;
	d.bytes = size;
	d.back = std::move(back);
	return d;
}
bool refused(BMessage& message, const GrantView& grant)
{
	if ((grant.flags & kScript) != 0 || !is_command(message)) {
		return false;
	}
	if (kDebug) {
		char text[160];
		(void)std::snprintf(text, sizeof text,
		                    "looper '%s': a command (%#x) by grant %u, which allows none",
		                    grant.core->name, unsigned(message.what), unsigned(grant.index));
		report(text);
	}
	Delivered* const d = delivery_of(message);
	if (d->debt != nullptr) {
		BMessage answer(B_MESSAGE_NOT_UNDERSTOOD);
		(void)answer.AddInt32("error", B_NOT_ALLOWED);
		make_delivery(answer).is_reply = true;
		(void)std::exchange(d->debt, nullptr)->answer(std::move(answer));
	}
	return true;
}

// ---- For the registrar --------------------------------------------------------------------------

MessageOrigin message_origin(const BMessage& message)
{
	const Delivered* const d = delivery_of(message);
	return d == nullptr ? MessageOrigin{.origin = Origin::none, .cookie = 0}
	                    : MessageOrigin{.origin = d->origin, .cookie = d->cookie};
}
BMessenger messenger_for(BHandler* handler, uint64 cookie, bool tell)
{
	const Ref<Target> target = MessengerAccess::target(BMessenger(handler));
	if (!target) {
		return {};
	}
	const auto& local = static_cast<const LocalTarget&>(*target);
	return MessengerAccess::messenger(local.with(cookie, tell ? uint32{kTell} : 0));
}
status_t mint(const BMessenger& messenger, kaos_handle_t* badge)
{
	const Ref<Target> target = MessengerAccess::target(messenger);
	if (!target || badge == nullptr) {
		return B_BAD_VALUE;
	}
	bool made = false;
	kaos_handle_t handle = 0;
	status_t status = target->handle_to_send(handle, made);
	if (status == B_OK && !made) {
		status = copy_handle(handle, handle);
	}
	*badge = status == B_OK ? handle : 0;
	return status;
}
BMessenger messenger_over(kaos_handle_t badge)
{
	return MessengerAccess::messenger(target_over(Ref<Cap>::adopt(new SharedHandle(badge))));
}
status_t revoke(const BMessenger& messenger)
{
	const Ref<Target> target = MessengerAccess::target(messenger);
	if (!target || !target->local()) {
		return B_BAD_VALUE;
	}
	static_cast<const LocalTarget&>(*target).revoke();
	return B_OK;
}

} // namespace BPrivate
