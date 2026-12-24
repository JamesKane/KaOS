// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The call path (LLD-02.2 §4): endpoints, calls, replies, and what each side's end does to a call.
//
// ONE OWNER. A blocked thread is on one queue, and whoever takes it off under that queue's lock
// owns it alone, with its registers, its message page's use and its reserved slots, until it wakes
// it. That is one wake, always: a killer that finds the thread on no queue leaves it to the owner.
//
//	caller:   Idle -> CallQueued (the endpoint's) -> Taking -> CallTaken (its token's) -> Replying
//	receiver: Idle -> RecvWaiting (the endpoint's) -> Delivering
//
// A REPLY TOKEN is a lock and a generation, one a thread, found by the thread's index. It is alive
// exactly while its thread is CallTaken with that generation, and both change under its lock. So
// it needs no pins and no references, and a handle to an earlier call's token finds it moved on.
//
// A BADGE is one session: a second kind of handle to the endpoint, whose value the server is told
// with each call. When its last CALL goes, the server is told that, once (§4.17). A call of the
// KERNEL's for a thread (§4.11) is a call like any other, but its answer goes to the asker's hook.
//
// Locks: an endpoint's or a token's, never both; a domain's table lock with neither. Nothing is
// released, destroyed or woken under one.
#pragma once

#include "../enter.hpp"
#include "../sched/scheduler.hpp"
#include "../vm/vm.hpp"
#include "../wait/wait.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>

namespace kaos::core::ipc {

namespace obj = kaos::object;
using sched::Idx;
using sched::IpcCap;
using sched::IpcState;
using sched::IpcThread;
using sched::KCall;
using sched::kNull;
using sched::ThreadSlot;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

inline constexpr uint32_t kQueueLimitDefault = 64, kQueueLimitMax = 4096;
inline constexpr uint32_t kWordsMax = 32, kCapsMax = 3;
inline constexpr uint32_t kReserve = kCapsMax + 1; // and a reply token
inline constexpr uint32_t kDrainUnits = 16;        // waiters a step of an endpoint's end
inline constexpr uint32_t kKernelWords = 8;        // of a kernel's call
inline constexpr uint32_t kSessionsMax = 65'536;   // an endpoint's; the Badge arena may be smaller

// §3.1. The header's lock covers the body.
struct alignas(64) EndpointSlot {
	obj::ObjectHeader header;
	uint32_t side; // holders of REPLY
	uint32_t limit;
	uint32_t queued;
	uint32_t kqueued;
	Idx callers_head; // a FIFO through q_next
	Idx callers_tail;
	Idx recv_head; // a stack through q_next
	uint32_t recv_count;
	Idx notice_head; // Badges
	Idx notice_tail;
	uint32_t notices;
	uint32_t sessions;
	Idx badges_head;
	uint32_t watch_head; // LLD-02.9
	uint8_t watch_count;
	uint8_t dead;
	uint8_t reserved0[6];
	uint64_t calls_total;
	uint64_t busy_total;
	uint64_t timeouts_total;
	// badge_revoke's walk (§4.18): where it is, 0: none; which one it is, and what it ends.
	Idx walk_at;
	uint32_t walk_serial;
	uint64_t walk_value;
	uint64_t reserved[11];
};
static_assert(sizeof(EndpointSlot) == 256 && offsetof(EndpointSlot, calls_total) == 128);

inline EndpointSlot& endpoint_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<EndpointSlot&>(o);
}

// §3.2. The reference on the endpoint is by name: it may die first.
struct alignas(64) BadgeSlot {
	obj::ObjectHeader header;
	uint64_t ep_gen;
	uint32_t ep_index;
	uint32_t side; // holders of CALL
	uint64_t value;
	Idx notice_next;
	// Under the endpoint's lock, like notice_next: its list of badges, and what became of this one.
	Idx prev;
	Idx next;
	uint32_t flags;
	uint64_t ep_koid;
	uint64_t reserved[2];
};
static_assert(sizeof(BadgeSlot) == 128 && offsetof(BadgeSlot, ep_koid) == 104);
inline constexpr uint32_t kBadgeLinked = 1, kBadgeNoticed = 2, kBadgeRevoked = 4;

inline BadgeSlot& badge_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<BadgeSlot&>(o);
}

template <class P>
concept IpcPlatform = wait::WaitPlatform<P> && requires(uint32_t pfn) {
	{ P::message_words(pfn) } -> std::same_as<uint64_t*>; // a frame's first words
	{ P::koids(pfn) } -> std::same_as<obj::KoidBlock&>;
};

// The host tests' and models' controls.
struct IpcFlaws {
	bool busy_keeps_caps = false; // a refused call's capabilities are not released
	bool token_unchecked = false; // a closed token's handle ends whatever call its thread is in
	bool lifo_callers = false;
	bool notice_queued = false;  // a notice does not look for a waiting receiver
	bool kernel_limited = false; // the queue's limit holds for the kernel's calls
	// The models' alone.
	bool posted_early = false;       // the watchers are told of a call before it is queued
	bool kill_unchecked = false;     // a taken caller's kill is not looked for
	bool expire_unchecked = false;   // an expiry ends whatever wait its thread has there now
	bool revoked_keeps_caps = false; // a reply nobody waits for does not release its capabilities
	bool dead_unchecked = false;     // a call does not look whether its endpoint is dead
	bool notice_on_refs = false;     // a session ends with its last handle, whatever its rights
	bool session_early = false;      // its place is given up before the server is told
	bool ends_on_refs = false;       // an endpoint outlives its last REPLY
	bool revoke_unmarked = false;    // a revoked session's end is told all the same
	bool revoke_passes = false;      // a call that found its badge before the revocation is queued
	bool walk_stays = false;         // a badge that ends does not move the walk that is at it on
	bool bound_dropped = false;      // a BOUNDED call's deadline ends when it is taken
};
template <class W> consteval IpcFlaws ipc_flaws_of()
{
	if constexpr (requires { W::ipc_flaws; }) {
		return W::ipc_flaws;
	} else {
		IpcFlaws f{};
#ifdef KAOS_IPC_FLAW_BUSY_KEEPS_CAPS
		f.busy_keeps_caps = true;
#endif
#ifdef KAOS_IPC_FLAW_TOKEN_UNCHECKED
		f.token_unchecked = true;
#endif
#ifdef KAOS_IPC_FLAW_LIFO_CALLERS
		f.lifo_callers = true;
#endif
#ifdef KAOS_IPC_FLAW_NOTICE_QUEUED
		f.notice_queued = true;
#endif
#ifdef KAOS_IPC_FLAW_BOUND_DROPPED
		f.bound_dropped = true;
#endif
#ifdef KAOS_IPC_FLAW_KERNEL_LIMITED
		f.kernel_limited = true;
#endif
		return f;
	}
}

template <IpcPlatform P, class S = sched::Scheduler<P>> class Ipc
{
  public:
	using W = typename P::W;
	using Order = sync::Order;
	using Status = obj::Status;
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Pinned = typename Kernel::Pinned;

	static void init()
	{
		using K = object::Kinds<W>;
		K::ops[uint8_t(obj::Kind::endpoint)] = {
		    .counted_right = KAOS_RIGHT_REPLY,
		    .side = [](obj::ObjectHeader& o) { return &endpoint_of(o).side; },
		    .on_side_zero = last_reply_gone,
		    .on_kill = endpoint_dies,
		    .teardown_small = no_callers,
		    .teardown_step = drain,
		};
		K::ops[uint8_t(obj::Kind::badge)] = {
		    .counted_right = KAOS_RIGHT_CALL,
		    .side = [](obj::ObjectHeader& o) { return &badge_of(o).side; },
		    .on_side_zero = last_call_gone,
		    .teardown_step = badge_ends,
		};
		K::ops[uint8_t(obj::Kind::reply_token)] = {.on_close = token_closed};
		Wait::sources[uint8_t(obj::Kind::endpoint)] = {
		    .right = KAOS_RIGHT_REPLY,
		    .head = [](obj::ObjectHeader& o) { return &endpoint_of(o).watch_head; },
		    .count = [](obj::ObjectHeader& o) { return &endpoint_of(o).watch_count; },
		    .now = readable,
		};
		const auto lock = [](uint64_t ref) -> uint32_t& { return queue_at(ref).lock; };
		Sched::register_queue(uint8_t(obj::Kind::endpoint),
		                      {.expire = expire, .unlink = unlink, .lock = lock});
		Sched::register_queue(uint8_t(obj::Kind::reply_token),
		                      {.expire = expire, .unlink = unlink, .lock = lock});
	}

	static constexpr bool is_call(uint64_t number)
	{
		return number >= KAOS_SYS_IPC_CALL && number <= KAOS_SYS_IPC_REPLY_RECV;
	}
	// The four calls, whole: the answer is in the caller's frame, or will be when it is woken. `t`
	// is no longer the caller's to look at when this returns.
	static void enter(uint32_t core, ThreadSlot& t, crucible::Frame& f)
	{
		const uint64_t number = crucible::frame_call_number(f);
		const auto a = [&](unsigned i) { return uint64_t{crucible::frame_arg(f, i)}; };
		if (number != KAOS_SYS_IPC_REPLY) {
			t.exit_kind = uint8_t(crucible::ExitKind::Short);
		}
		Out o{};
		switch (number) {
		case KAOS_SYS_IPC_CALL:
			o = call(core, t, a(0), a(1), a(2), a(3));
			break;
		case KAOS_SYS_IPC_RECV:
			o = recv(core, t, a(0), a(1));
			break;
		case KAOS_SYS_IPC_REPLY:
			o = reply(t, a(0), a(1), a(2));
			break;
		default:
			o = reply_recv(core, t, a(0), a(1), a(2), a(3), a(4));
			break;
		}
		if (o.now == Now::Waits) {
			Sched::block(core, t);
		} else if (o.now == Now::Refused) {
			complete(t, o.status);
		}
	}

	static Status endpoint_create(uint32_t core, uint32_t owner, uint32_t limit, uint32_t rights,
	                              obj::CapTable& into, uint64_t& h)
	{
		if (limit > kQueueLimitMax) {
			return Status::invalid;
		}
		return P::objects().create(
		    uint8_t(obj::Kind::endpoint), owner,
		    [&](obj::ObjectHeader& o) {
			    EndpointSlot& e = endpoint_of(o);
			    auto* b = reinterpret_cast<uint64_t*>(&e);
			    for (uint32_t i = obj::kHeaderBytes / 8; i < sizeof(e) / 8; i++) {
				    W::store(&b[i], 0, Order::relaxed);
			    }
			    e.limit = limit != 0 ? limit : kQueueLimitDefault;
		    },
		    rights, into, P::koids(core), h);
	}

	// §4.17. `limit` past the arena's size is the arena's to refuse. The badge is charged to the
	// endpoint's owner, whom the pin keeps.
	static Status badge_mint(uint32_t core, Pinned& ep, uint64_t value, uint32_t rights,
	                         obj::CapTable& into, uint64_t& h)
	{
		EndpointSlot& e = endpoint_of(*ep.obj);
		if (const Status s = k().add_ref(*ep.obj); s != Status::ok) {
			return s;
		}
		Status s = session_begin(e);
		if (s != Status::ok) {
			k().release_ref(*ep.obj, ep.gen);
			return s;
		}
		obj::ObjectHeader* b = nullptr;
		uint64_t gen = 0;
		s = k().make(
		    uint8_t(obj::Kind::badge), W::load32(&ep.obj->owner, Order::relaxed),
		    [&](obj::ObjectHeader& o) {
			    BadgeSlot& n = badge_of(o);
			    n.ep_gen = ep.gen;
			    n.ep_index = k().index_of(*ep.obj);
			    n.side = 0;
			    n.value = value;
			    n.notice_next = n.prev = n.next = kNull;
			    n.flags = 0;
			    n.ep_koid = W::load(&ep.obj->koid, Order::relaxed);
			    n.reserved[0] = n.reserved[1] = 0;
		    },
		    rights, P::koids(core), 1, b, gen);
		if (s != Status::ok) {
			session_end(e);
			k().release_ref(*ep.obj, ep.gen);
			return s;
		}
		link(e, badge_of(*b));
		s = k().install(into, *b, gen, rights, false, h);
		if (s != Status::ok) {
			k().destroy(*b, gen); // which ends the session: no one ever had it
		}
		return s;
	}

	// §4.18, a step at a time: every session of `value` that there was at the first one ends, and
	// the calls that wait with it. `cursor` is 0 at first; `failed` counts the calls. False: again.
	static bool badge_revoke(Pinned& ep, uint64_t value, uint64_t& cursor, uint64_t& failed)
	{
		EndpointSlot& e = endpoint_of(*ep.obj);
		obj::Resolved some[kRevokeStep];
		uint32_t n = 0;
		bool walked = false;
		{
			const Guard g(&e.header.lock, obj::kRankObject);
			if (cursor == 0 && e.walk_at == kNull) {
				e.walk_at = e.badges_head;
				e.walk_value = value;
				cursor = uint64_t{++e.walk_serial} | uint64_t{1} << 32;
				failed = 0;
			}
			// One walk at a time. Another's is brought to its end first: whose it is may be dead.
			for (uint32_t i = 0; i < kRevokeLook && n < kRevokeStep && e.walk_at != kNull; i++) {
				BadgeSlot& b = badge_at(e.walk_at);
				KAOS_WORLD_ASSERT(W, (b.flags & kBadgeLinked) != 0);
				if (b.value == e.walk_value && (b.flags & (kBadgeNoticed | kBadgeRevoked)) == 0) {
					b.flags |= kFlaws.revoke_unmarked ? 0 : kBadgeRevoked;
					some[n].kind = uint8_t(obj::Kind::badge);
					some[n].index = e.walk_at;
					some[n++].gen = obj::generation(W::load(&b.header.state, Order::relaxed));
				}
				e.walk_at = b.next;
			}
			walked = cursor != 0 &&
			         (e.walk_at == kNull || e.walk_serial != uint32_t(cursor)); // ended by another
		}
		for (uint32_t i = 0; i < n; i++) {
			Pinned b;
			if (k().pin_named(some[i], b) == Status::ok) {
				k().destroy(*b.obj, b.gen);
			}
		}
		if (!walked) {
			return false;
		}
		// No call with one of them can be queued any more.
		Idx out = kNull;
		uint32_t took = 0;
		{
			const Guard g(&e.header.lock, obj::kRankObject);
			Idx prev = kNull;
			for (Idx i = e.callers_head; i != kNull && took < kRevokeStep;) {
				ThreadSlot& c = Threads::thread_at(i);
				const Idx next = next_of(c);
				if (sched::ipc_of(c).badge == value) {
					remove_after(e, prev, c);
					next_of(c) = out;
					out = i;
					took++;
				} else {
					prev = i;
				}
				i = next;
			}
		}
		while (out != kNull) {
			ThreadSlot& c = Threads::thread_at(out);
			out = next_of(c);
			next_of(c) = kNull;
			release_caps(sched::ipc_of(c));
			complete(c, KAOS_REVOKED);
			Sched::wake(c);
		}
		failed += took;
		return took < kRevokeStep;
	}

	// What the asker does with the answer to its call: OK with the reply's tag and words, or the
	// status the call ended with. The thread is the hook's alone, its registers as they were.
	using KernelAnswer = void (*)(ThreadSlot&, uint32_t status, uint64_t tag, const uint64_t* words,
	                              uint32_t n);
	static inline constinit KernelAnswer kernel_answer[sched::kKCalls]{};

	// What a pager's Endpoint or Badge stands for, now.
	struct Session {
		uint32_t index;
		uint32_t owner; // the endpoint's domain
		uint64_t gen;
		uint64_t badge;
	};
	static Status session_of(uint8_t kind, uint32_t index, uint64_t gen, Session& out)
	{
		obj::Resolved r{};
		r.kind = kind;
		r.index = index;
		r.gen = gen;
		Pinned e;
		if (const Status s = pin_endpoint(r, e, out.badge); s != Status::ok) {
			return s;
		}
		out.index = k().index_of(*e.obj);
		out.gen = e.gen;
		out.owner = W::load32(&e.obj->owner, Order::relaxed);
		return Status::ok;
	}
	// A handle that may call an endpoint: `r`.
	static Status find_callable(ThreadSlot& t, uint64_t h, obj::Resolved& r)
	{
		if (const Status s = obj::resolve<W>(table(t), h, 0, 0, r); s != Status::ok) {
			return s;
		}
		if (r.kind != uint8_t(obj::Kind::badge) && r.kind != uint8_t(obj::Kind::endpoint)) {
			return Status::bad_handle;
		}
		return (r.rights & KAOS_RIGHT_CALL) != 0 ? Status::ok : Status::no_rights;
	}

	// §4.11: a call for the current thread, to incarnation `gen` of an endpoint. OK: it waits, or
	// is answered already; the hook has or will have the answer, and `t` is not the caller's to
	// look at. Else nothing happened, and the hook is not called.
	static uint32_t kernel_call(uint32_t core, ThreadSlot& t, uint32_t endpoint, uint64_t gen,
	                            uint64_t badge, KCall what, uint64_t tag, const uint64_t* words,
	                            uint32_t n)
	{
		const Out o = ask(core, t, endpoint, gen, badge, what, tag, words, n);
		if (o.now == Now::Waits) {
			Sched::block(core, t);
			return KAOS_OK;
		}
		sched::ipc_of(t).wait.kcall = uint8_t(KCall::None);
		return o.status;
	}

	// A thread's end (§4.15): it is on no queue. What its call had not handed over goes back.
	static void thread_end(ThreadSlot& t)
	{
		IpcThread& c = sched::ipc_of(t);
		release_caps(c);
		obj::table_unreserve<W>(table(t), c.reserve, c.reserve_count);
	}

  private:
	using Threads = sched::Threads<P>;
	using Sched = S;
	using Wait = wait::Wait<P, S>;
	using Guard = obj::TicketGuard<W>;
	using WakeHint = sched::WakeHint;
	static constexpr IpcFlaws kFlaws = ipc_flaws_of<W>();
	// A step of badge_revoke: badges looked at, and badges or calls ended.
	static constexpr uint32_t kRevokeStep = 16;
	static constexpr uint32_t kRevokeLook = [] {
		if constexpr (requires { W::revoke_look; }) {
			return W::revoke_look; // a model's
		}
		return uint32_t{64};
	}();

	enum class Now : uint8_t {
		Refused, // with `status`
		Written, // its answer is in its frame, and it runs on
		Waits,   // on a queue, or woken from it already
	};
	struct Out {
		Now now = Now::Refused;
		uint32_t status = KAOS_OK;
		// NOLINTBEGIN(google-explicit-constructor)
		constexpr Out(Now n = Now::Refused) : now(n) {}
		constexpr Out(uint32_t s) : status(s) {}
		constexpr Out(Status s) : status(uint32_t(s)) {}
		// NOLINTEND(google-explicit-constructor)
	};

	static Kernel& k() { return P::objects(); }
	static obj::CapTable& table(ThreadSlot& t) { return Threads::domain_at(t.domain).table; }
	static Idx index_of(ThreadSlot& t) { return Threads::index_of(t.header); }
	static void set_state(IpcThread& c, IpcState s) { c.wait.ipc_state = uint8_t(s); }
	static IpcState state(const IpcThread& c) { return IpcState(c.wait.ipc_state); }

	static KCall kcall(const IpcThread& c) { return KCall(c.wait.kcall); }

	// The answer of a thread the caller owns.
	static void complete(ThreadSlot& t, uint64_t status, uint64_t r1 = 0, uint64_t r2 = 0,
	                     uint64_t r3 = 0, uint64_t r4 = 0)
	{
		if (kcall(sched::ipc_of(t)) != KCall::None) {
			complete_kernel(t, uint32_t(status), 0, nullptr, 0);
			return;
		}
		set_state(sched::ipc_of(t), IpcState::Idle);
		crucible::Frame& f = Threads::saved(t).frame;
		answer(f, status, r1, r2, r3, r4);
		if constexpr (requires { P::answered(uint64_t{}, uint64_t{}, f); }) {
			P::answered(crucible::frame_call_number(f), 0, f);
		}
	}

	static void complete_kernel(ThreadSlot& t, uint32_t status, uint64_t tag, const uint64_t* words,
	                            uint32_t n)
	{
		IpcThread& c = sched::ipc_of(t);
		const KCall what = kcall(c);
		c.wait.kcall = uint8_t(KCall::None);
		set_state(c, IpcState::Idle);
		kernel_answer[uint8_t(what)](t, status, tag, words, n);
	}

	// ---- Messages (§4.1, §4.2) ---------------------------------------------------------------

	static bool meta_ok(ThreadSlot& t, uint64_t meta)
	{
		const uint32_t n = kaos_meta_words(meta), caps = kaos_meta_caps(meta);
		return (meta & KAOS_META_SEND_RESERVED) == 0 && n <= kWordsMax && caps <= n &&
		       (n == 0 || sched::ipc_of(t).msg_pfn != 0);
	}
	static uint64_t* words(ThreadSlot& t)
	{
		return P::message_words(uint32_t(sched::ipc_of(t).msg_pfn));
	}
	// Another thread of the sender's may be writing the page: each word is read once.
	static uint64_t read_word(const uint64_t* w) { return __atomic_load_n(w, __ATOMIC_RELAXED); }
	static void write_word(uint64_t* w, uint64_t v) { __atomic_store_n(w, v, __ATOMIC_RELAXED); }

	// The capabilities a message ends with, each with a reference of its own.
	static Status collect(ThreadSlot& t, uint64_t meta, IpcCap* caps, uint32_t& held)
	{
		held = 0;
		const uint32_t n = kaos_meta_words(meta), count = kaos_meta_caps(meta);
		for (uint32_t i = 0; i < count; i++) {
			Pinned p;
			Status s =
			    k().lookup(table(t), read_word(words(t) + n - count + i), 0, KAOS_RIGHT_GRANT, p);
			if (s == Status::ok) {
				s = k().add_ref(*p.obj);
			}
			const bool counted = s == Status::ok && (counted_right(p.kind) & p.rights) != 0;
			if (counted) {
				s = k().side_add(*p.obj);
				if (s != Status::ok) {
					k().release_ref(*p.obj, p.gen);
				}
			}
			if (s != Status::ok) {
				release(caps, held);
				return s;
			}
			caps[held++] = {p.gen | uint64_t{p.kind} << 48 | uint64_t{counted} << 56,
			                k().index_of(*p.obj), p.rights};
		}
		return Status::ok;
	}
	static uint32_t counted_right(uint8_t kind) { return object::Kinds<W>::counted_right(kind); }
	static uint64_t gen_of(const IpcCap& c) { return c.gen_kind & obj::kObjGenMask; }
	static uint8_t kind_of(const IpcCap& c) { return uint8_t(c.gen_kind >> 48); }
	static void release(IpcCap* caps, uint32_t& held)
	{
		while (held != 0) {
			const IpcCap& c = caps[--held];
			k().release_named(k().header(kind_of(c), c.index), gen_of(c), c.gen_kind >> 56 != 0);
		}
	}
	static void release_caps(IpcThread& c) { release(c.caps, c.caps_held); }

	// The koid of incarnation `gen`; 0 if it is gone. A slot's koid is cleared before its reuse.
	static uint64_t koid_of(const obj::ObjectHeader& o, uint64_t gen)
	{
		const uint64_t koid = W::load(&o.koid, Order::acquire);
		W::fence(Order::acquire);
		return obj::generation(W::load(&o.state, Order::relaxed)) == gen ? koid : 0;
	}
	// The message in `from`'s page, its last `count` words being `caps`, into `to`'s page and
	// table; and `token`, if there is one, whose handle this returns. The caller owns `to`.
	static uint64_t deliver(const uint64_t* from, ThreadSlot& to, uint32_t n, const IpcCap* caps,
	                        uint32_t count, const obj::Named* token)
	{
		uint64_t* const page = n != 0 ? words(to) : nullptr;
		for (uint32_t i = 0; i < n - count; i++) {
			write_word(page + i, read_word(from + i));
		}
		obj::Named named[kReserve];
		uint64_t h[kReserve]{};
		uint32_t all = 0;
		for (; all < count; all++) {
			const IpcCap& c = caps[all];
			named[all] = {kind_of(c), c.index, gen_of(c), c.rights,
			              koid_of(k().header(kind_of(c), c.index), gen_of(c))};
		}
		if (token != nullptr) {
			named[all++] = *token;
		}
		IpcThread& r = sched::ipc_of(to);
		obj::table_fill<W>(table(to), r.reserve, r.reserve_count, named, all, h);
		for (uint32_t i = 0; i < count; i++) {
			write_word(page + n - count + i, h[i]);
		}
		return token != nullptr ? h[count] : 0;
	}
	static uint64_t received(uint32_t n, uint32_t caps)
	{
		return uint64_t{n} | uint64_t{caps} << KAOS_META_RECV_CAPS_SHIFT;
	}

	// ---- Tokens (§3.3) -----------------------------------------------------------------------

	static obj::ObjectHeader& token_at(Idx thread)
	{
		return k().header(uint8_t(obj::Kind::reply_token), thread);
	}
	// The rest under the token's lock. 0 is no generation: the arena starts as zeroes.
	static uint64_t token_gen(const obj::ObjectHeader& o)
	{
		const uint64_t g = obj::generation(W::load(&o.state, Order::relaxed));
		return g != 0 ? g : 1;
	}
	static bool token_alive(const obj::ObjectHeader& o, uint64_t gen)
	{
		return W::load(&o.state, Order::relaxed) == gen * obj::kGenOne;
	}
	static void token_begin(obj::ObjectHeader& o, uint64_t gen)
	{
		W::store32(&o.meta, obj::make_meta(uint8_t(obj::Kind::reply_token), 0), Order::relaxed);
		W::store(&o.state, gen * obj::kGenOne, Order::relaxed);
	}
	static void token_end(obj::ObjectHeader& o, uint64_t gen)
	{
		W::store(&o.state, (gen + 1) * obj::kGenOne | obj::kDead, Order::relaxed);
	}
	// A taken caller off its token.
	static void untake(obj::ObjectHeader& o, uint64_t gen, ThreadSlot& c, IpcState next)
	{
		token_end(o, gen);
		Sched::wait_leave(c);
		set_state(sched::ipc_of(c), next);
	}
	// The one handle to it is closed: a call it has not answered is over (§4.8).
	static void token_closed(obj::ObjectHeader& o, uint64_t gen)
	{
		const Idx i = k().index_of(o);
		ThreadSlot* c = nullptr;
		{
			const Guard g(&o.lock, obj::kRankObject);
			const uint64_t now = kFlaws.token_unchecked ? token_gen(o) : gen;
			if (token_alive(o, now)) {
				c = &Threads::thread_at(i);
				untake(o, now, *c, IpcState::Replying);
			}
		}
		if (c != nullptr) {
			complete(*c, KAOS_CANCELED);
			Sched::wake(*c);
		}
	}

	// ---- An endpoint's queues (§4.4), under its lock -----------------------------------------

	static uint32_t& next_of(ThreadSlot& t) { return sched::wait_record(t).q_next; }
	// The kernel's calls have a count of their own, without a limit.
	static uint32_t& queued(EndpointSlot& e, ThreadSlot& c)
	{
		return kcall(sched::ipc_of(c)) == KCall::None ? e.queued : e.kqueued;
	}
	static void push_caller(EndpointSlot& e, ThreadSlot& c)
	{
		const Idx i = index_of(c);
		if (kFlaws.lifo_callers) {
			next_of(c) = e.callers_head;
			e.callers_tail = e.callers_head == kNull ? i : e.callers_tail;
			e.callers_head = i;
		} else {
			next_of(c) = kNull;
			(e.callers_tail != kNull ? next_of(Threads::thread_at(e.callers_tail))
			                         : e.callers_head) = i;
			e.callers_tail = i;
		}
		queued(e, c)++;
	}
	static ThreadSlot* pop_caller(EndpointSlot& e)
	{
		if (e.callers_head == kNull) {
			return nullptr;
		}
		ThreadSlot& c = Threads::thread_at(e.callers_head);
		e.callers_head = next_of(c);
		if (e.callers_head == kNull) {
			e.callers_tail = kNull;
		}
		queued(e, c)--;
		off(c, IpcState::Taking);
		return &c;
	}
	static ThreadSlot* pop_receiver(EndpointSlot& e)
	{
		if (e.recv_head == kNull) {
			return nullptr;
		}
		ThreadSlot& s = Threads::thread_at(e.recv_head);
		e.recv_head = next_of(s);
		e.recv_count--;
		off(s, IpcState::Delivering);
		return &s;
	}
	static void off(ThreadSlot& t, IpcState next)
	{
		next_of(t) = kNull;
		Sched::wait_leave(t);
		set_state(sched::ipc_of(t), next);
	}
	// From anywhere in its list; it is there.
	static void remove(EndpointSlot& e, ThreadSlot& t)
	{
		const bool caller = state(sched::ipc_of(t)) == IpcState::CallQueued;
		const Idx me = index_of(t);
		Idx prev = kNull;
		for (Idx i = caller ? e.callers_head : e.recv_head; i != me;) {
			prev = i;
			i = next_of(Threads::thread_at(i));
		}
		remove_after(e, prev, t);
	}
	static void remove_after(EndpointSlot& e, Idx prev, ThreadSlot& t)
	{
		const bool caller = state(sched::ipc_of(t)) == IpcState::CallQueued;
		Idx& to = prev != kNull ? next_of(Threads::thread_at(prev))
		          : caller      ? e.callers_head
		                        : e.recv_head;
		to = next_of(t);
		if (caller) {
			queued(e, t)--;
			if (e.callers_tail == index_of(t)) {
				e.callers_tail = prev;
			}
		} else {
			e.recv_count--;
		}
		off(t, IpcState::Idle);
	}

	// ---- The calls ---------------------------------------------------------------------------

	static constexpr uint64_t when(uint64_t deadline)
	{
		return deadline == 0 ? time::kNever : deadline;
	}
	static uint64_t queue_of(const Pinned& e)
	{
		return sched::queue_ref(uint8_t(obj::Kind::endpoint), k().index_of(*e.obj));
	}

	// What a call may be made to: an endpoint, or a session of one.
	static Status find_endpoint(ThreadSlot& t, uint64_t h, Pinned& e, uint64_t& badge, Pinned& b)
	{
		obj::Resolved r{};
		const Status s = find_callable(t, h, r);
		return s != Status::ok ? s : pin_endpoint(r, e, badge, b);
	}
	static Status pin_endpoint(const obj::Resolved& r, Pinned& e, uint64_t& badge)
	{
		Pinned b;
		return pin_endpoint(r, e, badge, b);
	}
	static Status pin_endpoint(const obj::Resolved& r, Pinned& e, uint64_t& badge, Pinned& b)
	{
		badge = 0;
		if (r.kind == uint8_t(obj::Kind::endpoint)) {
			return k().pin_named(r, e);
		}
		if (const Status s = k().pin_named(r, b); s != Status::ok) {
			return s;
		}
		const BadgeSlot& s = badge_of(*b.obj);
		badge = s.value;
		return k().pin_named(endpoint_name(s.ep_index, s.ep_gen), e);
	}
	static obj::Resolved endpoint_name(uint32_t index, uint64_t gen)
	{
		obj::Resolved r{};
		r.kind = uint8_t(obj::Kind::endpoint);
		r.index = index;
		r.gen = gen;
		return r;
	}

	// §4.5.
	static Out call(uint32_t core, ThreadSlot& t, uint64_t h, uint64_t tag, uint64_t meta,
	                uint64_t deadline)
	{
		Pinned e;
		Pinned session; // held until the call is queued: it cannot end unseen before
		uint64_t badge = 0;
		if (const Status s = find_endpoint(t, h, e, badge, session); s != Status::ok) {
			return s;
		}
		const bool bounded = (meta & KAOS_META_BOUNDED) != 0;
		meta &= ~uint64_t{KAOS_META_BOUNDED};
		if (!meta_ok(t, meta) || (bounded && deadline == 1)) {
			return KAOS_INVALID;
		}
		if (token_gen(token_at(index_of(t))) >= obj::kGenMax) {
			return KAOS_LIMIT; // Q-LLD-02.2.3
		}
		IpcThread& c = sched::ipc_of(t);
		if (const Status s = reserve(t); s != Status::ok) {
			return s;
		}
		if (const Status s = collect(t, meta, c.caps, c.caps_held); s != Status::ok) {
			return s;
		}
		c.tag = tag;
		c.meta = meta;
		c.badge = badge;
		c.deadline = bounded && !kFlaws.bound_dropped ? when(deadline) : time::kNever;
		const Out o = go(core, t, e, deadline, session.obj);
		if (o.now == Now::Refused && (o.status != KAOS_BUSY || !kFlaws.busy_keeps_caps)) {
			release_caps(c);
		}
		return o;
	}
	// §4.11.
	static Out ask(uint32_t core, ThreadSlot& t, uint32_t endpoint, uint64_t gen, uint64_t badge,
	               KCall what, uint64_t tag, const uint64_t* words, uint32_t n)
	{
		KAOS_WORLD_ASSERT(W, n <= kKernelWords);
		Pinned e;
		if (const Status s = k().pin_named(endpoint_name(endpoint, gen), e); s != Status::ok) {
			return s;
		}
		if (token_gen(token_at(index_of(t))) >= obj::kGenMax) {
			return KAOS_LIMIT;
		}
		IpcThread& c = sched::ipc_of(t);
		for (uint32_t i = 0; i < n; i++) {
			c.kmsg[i] = words[i];
		}
		c.wait.kcall = uint8_t(what);
		c.tag = tag;
		c.meta = n;
		c.badge = badge;
		c.deadline = time::kNever;
		return go(core, t, e, 0);
	}
	// The call in `t`'s record, to a receiver that waits or onto the queue.
	static Out go(uint32_t core, ThreadSlot& t, const Pinned& e, uint64_t deadline,
	              obj::ObjectHeader* session = nullptr)
	{
		ThreadSlot* server = nullptr;
		typename Wait::Watchers told;
		if constexpr (kFlaws.posted_early) {
			{
				const Guard g(&e.obj->lock, obj::kRankObject);
				Wait::watchers(*e.obj, uint8_t(obj::Kind::endpoint), told);
			}
			Wait::post(told, KAOS_WS_READABLE);
		}
		if (const uint32_t s = send(endpoint_of(*e.obj), e, t, deadline, session, server, told);
		    s != KAOS_OK) {
			return s;
		}
		if constexpr (!kFlaws.posted_early) {
			Wait::post(told, KAOS_WS_READABLE, 0, WakeHint::Sync); // §4.10
		}
		if (server != nullptr) {
			if (const uint32_t s = take(core, t, *server); s != KAOS_OK) {
				complete(*server, s);
				Sched::wake(*server);
				return s;
			}
			Sched::wake(*server, WakeHint::Sync);
		}
		return Now::Waits;
	}
	// Onto the endpoint's list, or a receiver off it for the caller to deliver to.
	static uint32_t send(EndpointSlot& e, const Pinned& pin, ThreadSlot& t, uint64_t deadline,
	                     obj::ObjectHeader* session, ThreadSlot*& server,
	                     typename Wait::Watchers& told)
	{
		const Guard g(&e.header.lock, obj::kRankObject);
		if (e.dead != 0 && !kFlaws.dead_unchecked) {
			return KAOS_REVOKED;
		}
		if (session != nullptr && (badge_of(*session).flags & kBadgeRevoked) != 0 &&
		    !kFlaws.revoke_passes) {
			return KAOS_REVOKED;
		}
		server = pop_receiver(e);
		if (server != nullptr) {
			set_state(sched::ipc_of(t), IpcState::Taking);
			e.calls_total++;
			return KAOS_OK;
		}
		if (deadline == 1) {
			return KAOS_WOULD_BLOCK;
		}
		const bool limited = kFlaws.kernel_limited || kcall(sched::ipc_of(t)) == KCall::None;
		if (limited && e.queued >= e.limit) {
			e.busy_total++;
			return KAOS_BUSY;
		}
		push_caller(e, t);
		set_state(sched::ipc_of(t), IpcState::CallQueued);
		Sched::wait_join(t, queue_of(pin), pin.gen, sched::WaitKind::Committed, when(deadline));
		Wait::watchers(e.header, uint8_t(obj::Kind::endpoint), told);
		return KAOS_OK;
	}

	// §4.10, under its lock.
	static uint64_t readable(obj::ObjectHeader& o)
	{
		const EndpointSlot& e = endpoint_of(o);
		return e.callers_head != kNull || e.notice_head != kNull ? uint64_t{KAOS_WS_READABLE} : 0;
	}

	static Status reserve(ThreadSlot& t)
	{
		IpcThread& c = sched::ipc_of(t);
		return obj::table_reserve<W>(table(t), c.reserve, c.reserve_count, kReserve);
	}

	// §4.7: the call of `c` to `s`, by whichever of them took the other off the endpoint; both are
	// this core's alone. On OK the caller waits on its token and the receiver has its answer.
	// Otherwise neither has: a message for a thread without a page.
	static uint32_t take(uint32_t core, ThreadSlot& c, ThreadSlot& s)
	{
		IpcThread& from = sched::ipc_of(c);
		const uint32_t n = kaos_meta_words(from.meta), count = from.caps_held;
		if (n != 0 && sched::ipc_of(s).msg_pfn == 0) {
			release_caps(from);
			return KAOS_LIMIT;
		}
		// All of the caller's that is needed later: it may be gone once it is on its token.
		uint64_t body[kWordsMax];
		const bool kernels = kcall(from) != KCall::None;
		for (uint32_t i = 0; i < n - count; i++) {
			body[i] = kernels ? from.kmsg[i % kKernelWords] : read_word(words(c) + i);
		}
		IpcCap caps[kCapsMax];
		for (uint32_t i = 0; i < count && i < kCapsMax; i++) {
			caps[i] = from.caps[i];
		}
		from.caps_held = 0;
		const uint64_t tag = from.tag, badge = from.badge,
		               koid = obj::next_koid<W>(k().koids, P::koids(core));
		const Idx i = index_of(c);
		obj::ObjectHeader& token = token_at(i);
		uint64_t gen = 0;
		bool doomed = false;
		{
			// Before its handle is anywhere: whoever finds that finds the call.
			const Guard g(&token.lock, obj::kRankObject);
			gen = token_gen(token);
			token_begin(token, gen);
			from.token_gen = gen;
			set_state(from, IpcState::CallTaken);
			Sched::wait_join(c, sched::queue_ref(uint8_t(obj::Kind::reply_token), i), gen,
			                 sched::WaitKind::Committed, from.deadline);
			if (!kFlaws.kill_unchecked && Sched::ending(c)) {
				untake(token, gen, c, IpcState::Idle);
				doomed = true;
			}
		}
		if (doomed) {
			Sched::wake(c); // to its end; the receiver's token is a dead one
		}
		const obj::Named named{uint8_t(obj::Kind::reply_token), i, gen, 0, koid};
		const uint64_t h = deliver(body, s, n, caps, count, &named);
		complete(s, KAOS_OK, tag, received(n, count) | (kernels ? KAOS_META_KERNEL : 0), badge, h);
		return KAOS_OK;
	}

	// §4.6.
	static Out recv(uint32_t core, ThreadSlot& t, uint64_t h, uint64_t deadline)
	{
		Pinned e;
		if (const Status s =
		        k().lookup(table(t), h, uint8_t(obj::Kind::endpoint), KAOS_RIGHT_REPLY, e);
		    s != Status::ok) {
			return s;
		}
		if (const Status s = reserve(t); s != Status::ok) {
			return s;
		}
		return receive(core, t, e, deadline);
	}
	static Out receive(uint32_t core, ThreadSlot& t, const Pinned& pin, uint64_t deadline)
	{
		EndpointSlot& e = endpoint_of(*pin.obj);
		ThreadSlot* c = nullptr;
		BadgeSlot* gone = nullptr;
		{
			const Guard g(&e.header.lock, obj::kRankObject);
			if (e.dead != 0) {
				return KAOS_REVOKED;
			}
			gone = pop_notice(e); // before any call
			c = gone == nullptr ? pop_caller(e) : nullptr;
			if (gone == nullptr && c == nullptr) {
				if (deadline == 1) {
					return KAOS_WOULD_BLOCK;
				}
				next_of(t) = e.recv_head;
				e.recv_head = index_of(t);
				e.recv_count++;
				set_state(sched::ipc_of(t), IpcState::RecvWaiting);
				Sched::wait_join(t, queue_of(pin), pin.gen, sched::WaitKind::Restartable,
				                 when(deadline));
				return Now::Waits;
			}
			e.calls_total += c != nullptr;
		}
		if (gone != nullptr) {
			tell(t, *gone);
			return Now::Written;
		}
		if (const uint32_t s = take(core, *c, t); s != KAOS_OK) {
			complete(*c, s);
			Sched::wake(*c);
			return s;
		}
		return Now::Written;
	}

	// §4.8. A reply's own errors, before anything has changed; else what became of it.
	struct Replied {
		Status refused = Status::ok; // OK: the token is used up
		uint32_t status = KAOS_OK;
		ThreadSlot* caller = nullptr; // to be woken
	};
	static Replied answer_call(ThreadSlot& t, uint64_t token_h, const obj::Resolved& r,
	                           uint64_t tag, uint64_t meta)
	{
		IpcCap caps[kCapsMax];
		uint32_t held = 0;
		if (const Status s = collect(t, meta, caps, held); s != Status::ok) {
			return {.refused = s};
		}
		obj::ObjectHeader& token = token_at(r.index);
		ThreadSlot* c = nullptr;
		bool kernels = false;
		{
			const Guard g(&token.lock, obj::kRankObject);
			if (token_alive(token, r.gen)) {
				c = &Threads::thread_at(r.index);
				kernels = kcall(sched::ipc_of(*c)) != KCall::None;
				if (!kernels || held == 0) {
					untake(token, r.gen, *c, IpcState::Replying);
				}
			}
		}
		if (kernels && held != 0) { // the kernel has no table for them
			release(caps, held);
			return {.refused = Status::invalid};
		}
		obj::Resolved closed{};
		(void)obj::table_close<W>(table(t), token_h, false, closed);
		if (c == nullptr) {
			if (!kFlaws.revoked_keeps_caps) {
				release(caps, held);
			}
			return {.status = KAOS_REVOKED};
		}
		const uint32_t n = kaos_meta_words(meta);
		if (kernels) {
			uint64_t body[kWordsMax];
			for (uint32_t i = 0; i < n; i++) {
				body[i] = read_word(words(t) + i);
			}
			complete_kernel(*c, KAOS_OK, tag, body, n);
			return {.caller = c};
		}
		if (n != 0 && sched::ipc_of(*c).msg_pfn == 0) {
			release(caps, held);
			complete(*c, KAOS_LIMIT);
			return {.status = KAOS_LIMIT, .caller = c};
		}
		(void)deliver(n != 0 ? words(t) : nullptr, *c, n, caps, held, nullptr);
		complete(*c, KAOS_OK, tag, received(n, held));
		return {.caller = c};
	}
	static Status find_token(ThreadSlot& t, uint64_t h, obj::Resolved& r)
	{
		return obj::resolve<W>(table(t), h, uint8_t(obj::Kind::reply_token), 0, r);
	}
	static Out reply(ThreadSlot& t, uint64_t h, uint64_t tag, uint64_t meta)
	{
		obj::Resolved token{};
		if (const Status s = find_token(t, h, token); s != Status::ok) {
			return s;
		}
		if (!meta_ok(t, meta)) {
			return KAOS_INVALID;
		}
		const Replied r = answer_call(t, h, token, tag, meta);
		if (r.refused != Status::ok) {
			return r.refused;
		}
		if (r.caller != nullptr) {
			Sched::wake(*r.caller);
		}
		return r.status;
	}
	// §4.9: every check of both halves, then the reply, then the receive. A caller that is gone, or
	// cannot take the reply, is not the server's to handle. An endpoint that is gone ends the
	// receive only: its last taken call is answered.
	static Out reply_recv(uint32_t core, ThreadSlot& t, uint64_t h, uint64_t tag, uint64_t meta,
	                      uint64_t endpoint, uint64_t deadline)
	{
		obj::Resolved token{};
		const Status found = find_token(t, h, token);
		if (found != Status::ok && found != Status::revoked) {
			return found;
		}
		Pinned e;
		const Status there =
		    k().lookup(table(t), endpoint, uint8_t(obj::Kind::endpoint), KAOS_RIGHT_REPLY, e);
		if (there != Status::ok && there != Status::revoked) {
			return there;
		}
		if (!meta_ok(t, meta)) {
			return KAOS_INVALID;
		}
		if (const Status s = reserve(t); s != Status::ok) {
			return s;
		}
		Replied r;
		if (found == Status::ok) {
			r = answer_call(t, h, token, tag, meta);
			if (r.refused != Status::ok) {
				return r.refused;
			}
		}
		const Out o = there == Status::ok ? receive(core, t, e, deadline) : Out(there);
		if (r.caller != nullptr) { // after the receive, which says whether this core is free for it
			Sched::wake(*r.caller, o.now == Now::Waits ? WakeHint::Sync : WakeHint::None);
		}
		return o;
	}

	// ---- Sessions (§4.17) --------------------------------------------------------------------

	static Status session_begin(EndpointSlot& e)
	{
		const Guard g(&e.header.lock, obj::kRankObject);
		if (e.dead != 0) {
			return Status::revoked;
		}
		if (e.sessions >= kSessionsMax) {
			return Status::limit;
		}
		e.sessions++;
		return Status::ok;
	}
	static void session_end(EndpointSlot& e, BadgeSlot* b = nullptr)
	{
		const Guard g(&e.header.lock, obj::kRankObject);
		e.sessions--;
		if (b == nullptr || (b->flags & kBadgeLinked) == 0) {
			return;
		}
		if (e.walk_at == k().index_of(b->header) && !kFlaws.walk_stays) {
			e.walk_at = b->next;
		}
		(b->prev != kNull ? badge_at(b->prev).next : e.badges_head) = b->next;
		if (b->next != kNull) {
			badge_at(b->next).prev = b->prev;
		}
		b->flags &= ~kBadgeLinked;
	}
	static void link(EndpointSlot& e, BadgeSlot& b)
	{
		const Guard g(&e.header.lock, obj::kRankObject);
		const Idx i = k().index_of(b.header);
		b.next = e.badges_head;
		if (b.next != kNull) {
			badge_at(b.next).prev = i;
		}
		e.badges_head = i;
		b.flags |= kBadgeLinked;
	}
	static BadgeSlot& badge_at(Idx i) { return badge_of(k().header(uint8_t(obj::Kind::badge), i)); }
	static BadgeSlot* pop_notice(EndpointSlot& e)
	{
		if (e.notice_head == kNull) {
			return nullptr;
		}
		BadgeSlot& b = badge_at(e.notice_head);
		e.notice_head = b.notice_next;
		if (e.notice_head == kNull) {
			e.notice_tail = kNull;
		}
		e.notices--;
		return &b;
	}
	static void push_notice(EndpointSlot& e, BadgeSlot& b)
	{
		const Idx i = k().index_of(b.header);
		b.notice_next = kNull;
		(e.notice_tail != kNull ? badge_at(e.notice_tail).notice_next : e.notice_head) = i;
		e.notice_tail = i;
		e.notices++;
		KAOS_WORLD_ASSERT(W,
		                  e.notices <= e.sessions); // once each, and before its place is another's
	}
	// The notice in a receiver's registers. Its reference on the badge goes.
	static void tell(ThreadSlot& s, BadgeSlot& b)
	{
		complete(s, KAOS_OK, KAOS_KMSG_BADGE_GONE, KAOS_META_KERNEL, b.value, 0);
		drop_notice(b);
	}
	static void drop_notice(BadgeSlot& b)
	{
		k().release_ref(b.header, obj::generation(W::load(&b.header.state, Order::relaxed)));
	}
	// The badge's last CALL went; whoever dropped it still has a reference. To a receiver that
	// waits, or before the calls.
	static void last_call_gone(obj::ObjectHeader& o)
	{
		BadgeSlot& b = badge_of(o);
		Pinned ep;
		if (kFlaws.notice_on_refs && W::load32(&o.refs, Order::relaxed) > 1) {
			return;
		}
		if (k().pin_named(endpoint_name(b.ep_index, b.ep_gen), ep) != Status::ok ||
		    k().add_ref(o) != Status::ok) {
			return; // the server is gone
		}
		EndpointSlot& e = endpoint_of(*ep.obj);
		if constexpr (kFlaws.session_early) {
			session_end(e);
		}
		ThreadSlot* s = nullptr;
		typename Wait::Watchers told;
		bool dead = false;
		{
			const Guard g(&e.header.lock, obj::kRankObject);
			dead = e.dead != 0 || (b.flags & kBadgeRevoked) != 0;
			if (!dead) {
				b.flags |= kBadgeNoticed;
				s = kFlaws.notice_queued ? nullptr : pop_receiver(e);
				if (s == nullptr) {
					push_notice(e, b);
					Wait::watchers(e.header, uint8_t(obj::Kind::endpoint), told);
				}
			}
		}
		if (s != nullptr) {
			tell(*s, b);
			Sched::wake(*s);
		} else if (dead) {
			drop_notice(b);
		}
		Wait::post(told, KAOS_WS_READABLE);
	}
	// The end of a badge, after its notice was taken: its place among the endpoint's sessions.
	static bool badge_ends(obj::ObjectHeader& o)
	{
		BadgeSlot& b = badge_of(o);
		Pinned ep;
		if (k().pin_named(endpoint_name(b.ep_index, b.ep_gen), ep) == Status::ok) {
			if constexpr (!kFlaws.session_early) {
				session_end(endpoint_of(*ep.obj), &b);
			}
			k().release_ref(*ep.obj, ep.gen);
		}
		return true;
	}

	// ---- The ends (§4.14, §4.15) -------------------------------------------------------------

	static bool on_endpoint(uint64_t ref) { return ref >> 56 == uint8_t(obj::Kind::endpoint); }
	static obj::ObjectHeader& queue_at(uint64_t ref)
	{
		return k().header(uint8_t(ref >> 56), uint32_t(ref));
	}
	// Under the lock of queue `ref`, which its thread may have left: is it there still? A dead
	// endpoint's slot is not reused before its queues are empty, so the reference is enough.
	static bool still_on(ThreadSlot& t, uint64_t ref)
	{
		return W::load(&sched::wait_record(t).blocked_ref, Order::relaxed) == ref;
	}

	// QueueOps::unlink. What it held goes at its end (thread_end).
	static bool unlink(ThreadSlot& t, uint64_t ref, sched::Ends ends)
	{
		obj::ObjectHeader& q = queue_at(ref);
		const Guard g(&q.lock, obj::kRankObject);
		if (!still_on(t, ref) || !sched::may_end(t, ends)) {
			return false; // whoever took it off wakes it
		}
		if (on_endpoint(ref)) {
			remove(endpoint_of(q), t);
		} else {
			untake(q, sched::ipc_of(t).token_gen, t, IpcState::Idle);
		}
		return true;
	}

	// QueueOps::expire. On its token only a BOUNDED call has a deadline: the reply to it finds the
	// token dead, as a killed caller's does.
	static void expire(ThreadSlot& t, uint64_t ref, uint64_t serial)
	{
		obj::ObjectHeader& q = queue_at(ref);
		{
			const Guard g(&q.lock, obj::kRankObject);
			if (!still_on(t, ref) ||
			    (!kFlaws.expire_unchecked && sched::wait_record(t).wait_serial != serial)) {
				return;
			}
			if (on_endpoint(ref)) {
				remove(endpoint_of(q), t);
				endpoint_of(q).timeouts_total++;
			} else {
				untake(q, sched::ipc_of(t).token_gen, t, IpcState::Replying);
			}
		}
		release_caps(sched::ipc_of(t));
		complete(t, KAOS_TIMED_OUT);
		Sched::wake(t);
	}

	// Its last REPLY holder went. The caller holds a pin or a reference.
	static void last_reply_gone(obj::ObjectHeader& o)
	{
		const uint64_t state = W::load(&o.state, Order::relaxed);
		if ((state & obj::kDead) == 0 && !kFlaws.ends_on_refs) {
			k().destroy(o, obj::generation(state));
		}
	}
	static void endpoint_dies(obj::ObjectHeader& o)
	{
		const Guard g(&o.lock, obj::kRankObject);
		endpoint_of(o).dead = 1;
	}
	// A caller's capabilities may be the last hold on another endpoint with callers of its own: the
	// reclaim thread's to unwind, not a stack's.
	static bool no_callers(obj::ObjectHeader& o)
	{
		const Guard g(&o.lock, obj::kRankObject);
		return endpoint_of(o).callers_head == kNull;
	}
	static bool drain(obj::ObjectHeader& o)
	{
		EndpointSlot& e = endpoint_of(o);
		for (uint32_t i = 0; i < kDrainUnits; i++) {
			ThreadSlot* t = nullptr;
			BadgeSlot* b = nullptr;
			{
				const Guard g(&o.lock, obj::kRankObject);
				b = pop_notice(e);
				t = b != nullptr ? nullptr : pop_caller(e);
				t = b != nullptr || t != nullptr ? t : pop_receiver(e);
			}
			if (b != nullptr) {
				drop_notice(*b);
				continue;
			}
			if (t == nullptr) {
				Wait::source_ends(o);
				return true;
			}
			release_caps(sched::ipc_of(*t));
			complete(*t, KAOS_REVOKED);
			Sched::wake(*t);
		}
		return false;
	}
};

} // namespace kaos::core::ipc
