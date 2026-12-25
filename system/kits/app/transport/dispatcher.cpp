// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The team's endpoint and the one thread that takes its calls (LLD-04.2 §3.1, §4.2). It never waits
// for a looper or for another team.
#include "team.hpp"

#include <algorithm>
#include <cstring>
#include <kaos/abi/calls.h>
#include <kaos/abi/syscall.h>

namespace BPrivate {

namespace {

enum Start : uint32 { kNotStarted, kStarting, kStarted, kFailed };

struct Team {
	uint32 state = kNotStarted; // slept on
	kaos_handle_t endpoint = 0;
	kaos_koid_t koid = 0;
	kaos_handle_t thread = 0;
	uint32 up = 0; // slept on, until `thread` is there
	std::atomic<bool> has_connections = false;
	std::atomic<SessionHandler> session = nullptr;
};
constinit Team g_team;

struct Records {
	struct Place {
		Ref<Record> record;
		uint32 generation = 1;
	};
	benaphore lock = BENAPHORE_INITIALIZER;
	std::vector<Place> all;
	std::vector<uint32> free;
};
Records& records()
{
	static auto* const all = new Records;
	return *all;
}

} // namespace

// ---- Records ------------------------------------------------------------------------------------

Record::~Record() = default;
uint64 Record::deposit(uint32, bool, Letter&)
{
	return kNotAllowed;
}
uint64 Record::fetch(uint32, uint32, Letter&, Lent&)
{
	return kNotAllowed;
}
uint64 Record::join(uint64, const GrantView&, Letter&)
{
	return kNotAllowed;
}
uint64 Record::port_write(Letter&, uint64, bool&)
{
	return kNotAllowed;
}

status_t enter_record(BadgeKind kind, Ref<Record> record)
{
	Records& all = records();
	const BenaphoreGuard hold(all.lock);
	if (all.free.empty()) {
		if (all.all.size() > BadgeValue::kMaxIndex) {
			return B_NO_MEMORY;
		}
		all.free.reserve(all.all.size() + 1);
		all.all.emplace_back();
		all.free.push_back(uint32(all.all.size() - 1));
	}
	const uint32 index = all.free.back();
	all.free.pop_back();
	record->value = BadgeValue::make(kind, index, all.all[index].generation);
	all.all[index].record = std::move(record);
	return B_OK;
}
Ref<Record> record_of(uint64 value)
{
	const BadgeValue v(value);
	Records& all = records();
	const BenaphoreGuard hold(all.lock);
	if (v.index >= all.all.size()) {
		return {};
	}
	const Ref<Record>& r = all.all[v.index].record;
	return r && r->value == value ? r : Ref<Record>();
}
void drop_record(uint64 value)
{
	const BadgeValue v(value);
	Records& all = records();
	Ref<Record> last; // let go of outside
	const BenaphoreGuard hold(all.lock);
	if (v.index < all.all.size() && all.all[v.index].record &&
	    all.all[v.index].record->value == value) {
		Records::Place& place = all.all[v.index];
		last = std::exchange(place.record, {});
		place.generation += place.generation == UINT32_MAX ? 2 : 1;
		all.free.push_back(v.index);
	}
}

// ---- Received capabilities ----------------------------------------------------------------------

constinit std::atomic<uint32> g_received_handles = 0;

#ifdef KAOS_BE_COUNTS
std::atomic<uint64> g_senders_gone;
#endif

Ref<Cap> received_cap(Handle handle)
{
	auto cap = Ref<SharedHandle>::adopt(new SharedHandle(handle.get(), &g_received_handles));
	[[maybe_unused]] const kaos_handle_t now_its = handle.leave();
	(void)g_received_handles.fetch_add(1, std::memory_order_relaxed);
	return cap;
}
Ref<CapSet> received_caps(Letter& letter)
{
	auto set = Ref<CapSet>::adopt(new CapSet);
	for (uint32 i = 0; i < letter.caps; i++) {
		set->caps.push_back(received_cap(letter.take(i)));
	}
	return set;
}

status_t SentHandles::add(const Cap& cap)
{
	handles_.reserve(handles_.size() + 1);
	made_.reserve(made_.size() + 1);
	kaos_handle_t handle = 0;
	bool made = false;
	const status_t status = cap.handle_to_send(handle, made);
	if (status == B_OK) {
		handles_.push_back(handle);
		if (made) {
			made_.emplace_back(handle);
		}
	}
	return status;
}

uint64 give_caps(const std::vector<Ref<Cap>>& caps, uint32 from, Letter& answer, Lent& lent)
{
	if (from >= caps.size()) {
		return kBadRequest;
	}
	SentHandles handles;
	const auto end = uint32(std::min<size_t>(caps.size(), size_t{from} + kCallCaps));
	for (uint32 i = from; i < end; i++) {
		if (!caps[i] || handles.add(*caps[i]) != B_OK) {
			return kNoMemory;
		}
	}
	answer.add(caps.size() - end);
	for (size_t i = 0; i < handles.size(); i++) {
		answer.add_cap(handles[i]);
	}
	lent.caps.assign(caps.begin() + from, caps.begin() + end);
	lent.made = handles.leave_made();
	return kDone;
}

// ---- Messages and their bytes -------------------------------------------------------------------

status_t flatten(const BMessage& message, const DeliveryOut& out, FlatOut& flat)
{
	const MessageData* const data = MessageAccess::data(message);
	FlatPlan plan;
	status_t status = plan_flat(data, out, true, plan);
	if (status == B_OK) {
		flat.bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(plan.size));
		flat.caps.clear();
		flat.caps.reserve(plan.caps);
		status = write_flat(data, message.what, out, plan, flat.bytes->data(), &flat.caps);
	}
	return status;
}
status_t unflatten(Ref<FlatBuffer> bytes, Ref<CapSet> caps, BMessage& message)
{
	const auto count = uint32(caps->caps.size());
	const uint32 what = bytes->size() < sizeof(FlatHeader) ? 0 : header_of(*bytes).what;
	std::unique_ptr<MessageData> data;
	const status_t status = read_flat(std::move(bytes), CapRange{std::move(caps), 0}, count, data);
	if (status == B_OK) {
		MessageAccess::put(message, what, std::move(data));
	}
	return status;
}
Ref<Target> return_address(const FlatHeader& header, const CapSet& caps)
{
	return header.reply_cap == 0 ? Ref<Target>()
	                             : target_over(caps.caps[size_t{header.reply_cap} - 1]);
}

// ---- The endpoint -------------------------------------------------------------------------------

namespace {

struct Answer {
	uint64 tag = kDone;
	Letter letter;
	Lent lent;
	bool later = false; // somebody else answers
};

// §4.3, at the receiver.
uint64 arrive(Letter& in, uint64 token, const GrantView& grant, bool asks, Answer& answer)
{
	if (!kTransportFlaws.any_handles &&
	    g_received_handles.load(std::memory_order_relaxed) + in.caps > kTeamHandles) {
		return kWouldBlock;
	}
	const uint32 size = in.plain() * uint32(sizeof(uint64));
	auto bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(size));
	std::memcpy(bytes->data(), in.words, size);
	const Ref<CapSet> caps = received_caps(in);
	auto message = std::make_unique<BMessage>();
	if (unflatten(bytes, caps, *message) != B_OK) {
		return kBadRequest;
	}
	const FlatHeader& h = header_of(*bytes);
	if (h.route != 0 || h.reply_id != 0 || (h.flags & kReplyWanted) != 0) {
		return kBadRequest;
	}
	Delivered& d = mark_arrival(*message, grant, return_address(h, *caps), size);
	if (asks) {
		d.debt = answer_by_token(token);
		d.was_waited_for = true;
	}
	if (refused(*message, grant)) {
		answer.later = asks;
		return kDone;
	}
	const status_t status = grant.core->queue.append(message.get());
	if (status == B_OK) {
		[[maybe_unused]] const BMessage* const queued = message.release();
		answer.letter.add(grant.core->serial);
		answer.later = asks;
		return kDone;
	}
	if (asks) {
		forget_token(*d.debt);
	}
	return status == B_WOULD_BLOCK ? kWouldBlock : status == B_NO_MEMORY ? kNoMemory : kNotFound;
}

uint64 join(Letter& in, uint64 value, const GrantView& grant, Letter& answer)
{
	if (in.count != 1 || in.caps != 1) {
		return kBadRequest;
	}
	const Handle badge = in.take(0);
	kaos_cap_info info{};
	if (!facts_of(badge.get(), info) || info.kind != KAOS_KIND_BADGE || info.aux0 != g_team.koid) {
		return kBadRequest;
	}
	const Ref<Record> connection = record_of(info.aux1);
	return connection ? connection->join(value, grant, answer) : uint64{kNotFound};
}

// What a call on a messenger's badge asks for.
uint64 for_messenger(uint64 tag, Letter& in, uint64 value, uint64 token, Answer& answer)
{
	GrantView grant;
	if (!grant_of(value, grant) || grant.core->looper.load(std::memory_order_acquire) == nullptr) {
		return kNotFound;
	}
	switch (tag) {
	case kProbe:
		answer.letter.add(kWireVersion);
		answer.letter.add(uint64(own_team()));
		answer.letter.add(grant.core->serial);
		return kDone;
	case kSession:
		if (const SessionHandler handler = g_team.session.load(std::memory_order_acquire)) {
			return handler(grant.cookie, in);
		}
		return kUnsupported;
	case kMessage:
	case kAsk:
		return arrive(in, token, grant, tag == kAsk, answer);
	case kConnect:
		return accept_connection(value, grant, in, answer.lent.made, answer.letter);
	case kJoin:
		return join(in, value, grant, answer.letter);
	default:
		return kNotAllowed;
	}
}

uint64 for_record(uint64 tag, Letter& in, uint64 value, uint64 token, Answer& answer)
{
	const Ref<Record> record = record_of(value);
	if (tag == kProbe) {
		answer.letter.add(kWireVersion);
		answer.letter.add(uint64(own_team()));
		answer.letter.add(0);
		return kDone;
	}
	if (!record) {
		return kNotFound;
	}
	const uint32 first = uint32(in.words[0]);
	switch (tag) {
	case kDeposit:
		return in.plain() != 1
		           ? uint64{kBadRequest}
				   : record->deposit(first, (in.words[0] >> 32 & kDepositDrop) != 0, in);
	case kFetch:
		return in.count != 2 || in.caps != 0
		           ? uint64{kBadRequest}
				   : record->fetch(first, uint32(in.words[1]), answer.letter, answer.lent);
	case kPortWrite:
		return record->port_write(in, token, answer.later);
	default:
		return kNotAllowed;
	}
}

void gone(uint64 value)
{
	if (BadgeValue(value).kind == BadgeKind::messenger) {
		leave_grant(value);
	} else if (const Ref<Record> record = record_of(value)) {
		record->gone();
	}
}

status_t dispatcher(void*)
{
	g_team.thread = own_thread();
	__atomic_store_n(&g_team.up, 1, __ATOMIC_RELEASE);
	word_wake_all(&g_team.up);
	Letter in;
	uint64 owed = 0; // the token of a call whose answer has no capabilities
	uint64 owed_tag = 0;
	uint64 owed_meta = 0;
	bigtime_t looked = system_time();
	for (;;) {
		const bool looks = g_team.has_connections.load(std::memory_order_acquire);
		const Deadline until = looks ? deadline_in(kIdleTime / 2) : kForEver;
		const bool replies = owed != 0;
		const kaos_sysret r =
		    replies ? kaos_syscall_short(KAOS_SYS_IPC_REPLY_RECV, std::exchange(owed, 0), owed_tag,
			                             owed_meta, g_team.endpoint, until)
			        : kaos_syscall_short(KAOS_SYS_IPC_RECV, g_team.endpoint, until, 0, 0, 0);
		if (r.status == KAOS_OK) {
			in.receive(r.r2);
		}
		if (const bigtime_t now = system_time(); looks && now - looked >= kIdleTime / 2) {
			looked = now;
			if (close_idle(now) == 0) {
				g_team.has_connections.store(false, std::memory_order_release);
				if (close_idle(now) != 0) { // one was opened in between
					g_team.has_connections.store(true, std::memory_order_release);
				}
			}
		}
		if (r.status == KAOS_BAD_HANDLE && !replies) {
			stop("the team's endpoint is gone");
			return B_ERROR;
		}
		if (r.status != KAOS_OK) { // the time is over; or there is no memory now, or the asker
		                           // whose answer this was has gone
			if (r.status == KAOS_NO_MEMORY || r.status == KAOS_LIMIT) {
				(void)snooze(1000);
			}
			continue;
		}
		if (kaos_meta_from_kernel(r.r2) != 0) {
			if (r.r1 == KAOS_KMSG_BADGE_GONE) {
				gone(r.r3);
			}
			continue;
		}
		Answer answer;
		try {
			answer.tag = BadgeValue(r.r3).kind == BadgeKind::messenger
			                 ? for_messenger(r.r1, in, r.r3, r.r4, answer)
			                 : for_record(r.r1, in, r.r3, r.r4, answer);
		} catch (const std::bad_alloc&) {
			answer.tag = kNoMemory;
		}
		in.clear();
		if (answer.later) {
			continue;
		}
		if (answer.tag != kDone && answer.tag != kOther) {
			answer.letter.clear();
		}
		const uint64 meta = answer.letter.send();
		if (answer.letter.caps == 0) {
			owed = r.r4;
			owed_tag = answer.tag;
			owed_meta = meta;
		} else { // at once, so that this side's own handles are closed before it sleeps
			const kaos_sysret sent =
			    kaos_syscall(KAOS_SYS_IPC_REPLY, r.r4, answer.tag, meta, 0, 0, 0);
			if (sent.status != KAOS_OK) { // whoever asked does not wait for that
				(void)kaos_syscall(KAOS_SYS_IPC_REPLY, r.r4, kNoMemory, 0, 0, 0, 0);
			}
		}
	}
}

status_t start()
{
	kaos_sysret r = kaos_syscall(KAOS_SYS_ENDPOINT_CREATE, kEndpointLimit, 0, 0, 0, 0, 0);
	if (r.status != KAOS_OK) {
		return B_NO_MEMORY;
	}
	kaos_cap_info info{};
	if (!facts_of(r.r1, info)) {
		return B_ERROR;
	}
	g_team.endpoint = r.r1;
	g_team.koid = info.koid;
	const thread_id thread =
	    spawn_thread(dispatcher, "libbe calls", B_URGENT_DISPLAY_PRIORITY, nullptr);
	const status_t status = thread < 0 ? status_t(thread) : resume_thread(thread);
	if (status != B_OK) {
		close_handle(g_team.endpoint);
	}
	return status;
}

} // namespace

status_t transport_start()
{
	for (;;) {
		uint32 state = __atomic_load_n(&g_team.state, __ATOMIC_ACQUIRE);
		switch (state) {
		case kStarted:
			return B_OK;
		case kStarting:
			(void)word_wait(&g_team.state, state, kForEver);
			break;
		default: // also after a failure: there may be memory now
			if (__atomic_compare_exchange_n(&g_team.state, &state, kStarting, false,
			                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
				const status_t status = start();
				__atomic_store_n(&g_team.state, status == B_OK ? kStarted : kFailed,
				                 __ATOMIC_RELEASE);
				word_wake_all(&g_team.state);
				return status;
			}
		}
	}
}
kaos_koid_t own_endpoint()
{
	return __atomic_load_n(&g_team.state, __ATOMIC_ACQUIRE) == kStarted ? g_team.koid : 0;
}
kaos_handle_t dispatcher_thread()
{
	if (transport_start() != B_OK) {
		return 0;
	}
	while (__atomic_load_n(&g_team.up, __ATOMIC_ACQUIRE) == 0) {
		(void)word_wait(&g_team.up, 0, kForEver);
	}
	return g_team.thread;
}
status_t mint_badge(uint64 value, Handle& badge)
{
	const kaos_sysret r = kaos_syscall(KAOS_SYS_BADGE_MINT, g_team.endpoint, value, 0, 0, 0, 0);
	if (r.status == KAOS_OK) {
		badge = Handle(r.r1);
	}
	return r.status == KAOS_OK ? B_OK : B_NO_MEMORY;
}
void revoke_badges(uint64 value)
{
	(void)kaos_syscall(KAOS_SYS_BADGE_REVOKE, g_team.endpoint, value, 0, 0, 0, 0);
}
void transport_nudge()
{
	if (g_team.has_connections.exchange(true, std::memory_order_acq_rel)) {
		return;
	}
	// Its sleep has no end: a notice from the kernel ends it. No record has this value.
	Handle badge;
	(void)mint_badge(BadgeValue::make(BadgeKind::held, BadgeValue::kMaxIndex, 0), badge);
}
void set_session_handler(SessionHandler handler)
{
	g_team.session.store(handler, std::memory_order_release);
}

} // namespace BPrivate
