// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the models of the kernel's calls are made of: LLD-02.9's (wait/wait.cpp) and LLD-02.2's
// (ipc/ipc.cpp). It is LLD-01.8 §4.10's checked build of the core: the kernel's own templates over
// CheckedWorld and a platform of slots.
//
// A model thread is a user thread that makes calls. It blocks on its own counter, which `Mini`, a
// scheduler of nothing else, raises when the kernel wakes it; a wake too many or on a queue still
// is an error. What waits for an answer finds it in its frame, or makes its call again. A scenario
// about the scheduler takes the kernel's own instead (`Cores`): a model thread is then a core.
//
// The model's words are the locks, the object headers, the words address waits look at and the
// rings. What the locks cover is plain: it follows from their order.
#pragma once

#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <debug/debug.hpp>
#include <ipc/ipc.hpp>
#include <memory>
#include <sched/reap.hpp>
#include <wait/addr.hpp>
#include <wait/doorbell.hpp>

namespace kaos::model::kit {

namespace ck = kaos::check;
namespace ipc = kaos::core::ipc;
namespace obj = kaos::object;
namespace sched = kaos::core::sched;
namespace wait = kaos::core::wait;
using ck::CheckedWorld;
using ck::Model;
using ck::Region;
using ck::Result;
using kaos::core::object::DomainSlot;
using kaos::sync::Order;
using sched::ThreadSlot;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

constexpr uint32_t kThreads = 7, kSlots = 4;    // slot 0 is never issued
constexpr uint32_t kTokens = 5;                 // of threads 1 to 5
constexpr uint32_t kReclaim = kThreads;         // counters: the threads', the reclaim threads'
constexpr uint32_t kSaid = kReclaim + kThreads; // and one for the scenarios
constexpr uint32_t kKicks = kSaid + 1;          // the cores', in a scenario of `Cores`
constexpr uint32_t kCores = 2;
constexpr uint32_t kMoved = kKicks + kCores; // for whoever polls
constexpr uint64_t kFrameBytes = 4096;

// ---- Memory
// --------------------------------------------------------------------------------------

struct alignas(4096) Page {
	std::array<std::byte, kFrameBytes> bytes;
};
struct Arena {
	obj::Kind kind{};
	uint32_t slot_bytes = 0;
	uint32_t slots = 0;
	Page* memory = nullptr;
	obj::ArenaDesc desc{};
};
inline std::array<Page, 3> g_thread_slots;
inline std::array<Page, 1> g_signals, g_sets, g_registrations, g_bells, g_endpoints, g_tokens,
    g_badges, g_sched_contexts;
inline std::array<Page, kThreads> g_messages; // the threads' message pages
inline std::array<Page, 2> g_domains;
inline std::array<Page, kThreads> g_contexts;
inline std::array<Page, 8> g_tables;
inline uint32_t g_tables_used;

template <class Slot> constexpr uint32_t bytes_of = uint32_t(sizeof(Slot));
inline std::array<Arena, 10> g_arenas{{
    {obj::Kind::thread, bytes_of<ThreadSlot>, kThreads + 1, g_thread_slots.data(), {}},
    {obj::Kind::signal, bytes_of<wait::SignalSlot>, kSlots, g_signals.data(), {}},
    {obj::Kind::wait_set, bytes_of<wait::WaitSetSlot>, kSlots, g_sets.data(), {}},
    {obj::Kind::registration, bytes_of<wait::RegistrationSlot>, kSlots, g_registrations.data(), {}},
    {obj::Kind::doorbell, bytes_of<wait::DoorbellSlot>, kSlots, g_bells.data(), {}},
    {obj::Kind::endpoint, bytes_of<ipc::EndpointSlot>, kSlots, g_endpoints.data(), {}},
    {obj::Kind::reply_token, obj::kHeaderBytes, kThreads + 1, g_tokens.data(), {}},
    {obj::Kind::domain, bytes_of<DomainSlot>, 3, g_domains.data(), {}},
    {obj::Kind::badge, bytes_of<ipc::BadgeSlot>, kSlots + 1, g_badges.data(), {}},
    {obj::Kind::sched_context, bytes_of<sched::SchedContextSlot>, 3, g_sched_contexts.data(), {}},
}};
static_assert(sizeof(ThreadSlot) * (kThreads + 1) <= sizeof(g_thread_slots) &&
              sizeof(DomainSlot) * 3 <= sizeof(g_domains) &&
              sizeof(sched::SchedContextSlot) * 3 <= sizeof(Page));

inline std::array<obj::ReclaimQueue, kThreads + 1> g_reclaim;
inline std::array<obj::KoidBlock, kThreads + 1> g_koids;
inline wait::WaitBucket g_bucket;
inline std::array<uint32_t, 2> g_space_locks;     // the domains'
inline std::array<std::int64_t, kThreads> g_seen; // a thread's own count of its wakes

// Every 32-bit lock's word in the model, by the lock's address; entered in `reset`.
struct Locks {
	std::array<uint64_t, 34> word;
	std::array<const uint32_t*, 34> of;
	uint32_t count;

	void add(const uint32_t* p)
	{
		if (count == of.size()) {
			std::abort();
		}
		of[count++] = p;
	}
	uint64_t* find(const uint32_t* p)
	{
		for (uint32_t i = 0; i < count; i++) {
			if (of[i] == p) {
				return &word[i];
			}
		}
		ck::expect(false, "a lock the model does not know");
		return word.data();
	}
};
inline Locks g_locks;

inline obj::ObjectHeader& slot(obj::Kind kind, uint32_t i)
{
	for (const Arena& a : g_arenas) {
		if (a.kind == kind) {
			return *reinterpret_cast<obj::ObjectHeader*>(a.memory->bytes.data() +
			                                             std::size_t{i} * a.slot_bytes);
		}
	}
	std::abort();
}
inline DomainSlot& domain(uint32_t i)
{
	return kaos::core::object::domain_of(slot(obj::Kind::domain, i));
}
inline uint32_t g_setup_core; // what `reset` does, it does on this core
inline uint32_t self() // the model thread, which is the kernel's thread self() + 1 and a core
{
	const int t = ck::current_thread();
	return t >= 0 ? uint32_t(t) : g_setup_core;
}

// ---- The world and its platform
// --------------------------------------------------------------------

struct Flaws {
	wait::WaitFlaws wait{};
	wait::BellFlaws bell{};
	wait::AddrFlaws addr{};
	ipc::IpcFlaws ipc{};
	sched::SchedFlaws sched{};
	obj::LifeFlaws life{};
	kaos::core::debug::DebugFlaws debug{};
	sched::ThreadFlaws threads{};
	sched::ReapFlaws reap{};
	bool space_unlocked = false; // an address is translated, and its space let go
	bool serial_kept = false;    // a queue's join and leave do not count as new waits
};

struct Pollers {
	uint32_t waiting, moves; // and the locks let go of
	std::array<uint32_t, kThreads> since;
	std::array<bool, kThreads> turning;
	std::int64_t told;
};
inline Pollers g_pollers;
inline bool g_frame_freed;                         // the first memory's frame
alignas(8) inline std::array<uint32_t, 4> g_words; // word 0: the first memory's; 2: the second's

inline bool g_reaps; // the scenario is about domains: they can be made, and are reaped

template <Flaws F> struct World : CheckedWorld {
	static constexpr wait::WaitFlaws wait_flaws = F.wait;
	static constexpr wait::BellFlaws bell_flaws = F.bell;
	static constexpr wait::AddrFlaws addr_flaws = F.addr;
	static constexpr ipc::IpcFlaws ipc_flaws = F.ipc;
	static constexpr sched::SchedFlaws sched_flaws = F.sched;
	static constexpr obj::LifeFlaws life_flaws = F.life;
	static constexpr kaos::core::debug::DebugFlaws debug_flaws = F.debug;
	static constexpr sched::ThreadFlaws thread_flaws = F.threads;
	static constexpr sched::ReapFlaws reap_flaws = F.reap;
	static constexpr bool space_unlocked = F.space_unlocked;
	static constexpr bool serial_kept = F.serial_kept;
	static constexpr uint32_t wake_units = 2;
	static constexpr uint32_t revoke_look = 1;
	static constexpr obj::TableFlaws table_flaws{.no_reuse_delay = true};
	static uint32_t core() { return self(); }
	static void signal(unsigned n)
	{
		if (ck::current_thread() >= 0) { // `reset` has nobody to wake
			ck::kernel_add(int(kReclaim + n));
		}
	}
	// A word outside the model's regions is read as it is, so the reader's history must have it.
	static uint64_t load(const void* p, Order o)
	{
		const uint64_t v = CheckedWorld::load(p, o);
		ck::observe(v);
		return v;
	}
	static uint32_t load32(const uint32_t* p, Order o)
	{
		ck::expect(p != g_words.data() || !g_frame_freed, "a freed frame was read");
		const uint32_t v = CheckedWorld::load32(p, o);
		ck::observe(v);
		return v;
	}
	// A dead object's body is zeroes and not the kernel's poison: an index found there is slot 0's,
	// which is no object's, and not one outside the model.
	static void store(void* p, uint64_t v, Order o)
	{
		CheckedWorld::store(p, v == kaos::core::object::kBodyPoison ? 0 : v, o);
	}
	static void lock32(uint32_t* p)
	{
		CheckedWorld::lock(g_locks.find(p));
		g_pollers.since[self()] = g_pollers.moves;
	}
	static void unlock32(uint32_t* p)
	{
		CheckedWorld::unlock(g_locks.find(p));
		moved();
	}
	static uint32_t fetch_add32(uint32_t* p, uint32_t v, Order o)
	{
		const uint32_t was = CheckedWorld::fetch_add32(p, v, o);
		moved();
		return was;
	}
	// A turn of a loop that looks at what is plain in the model, and so would never let go: it
	// waits until a lock is let go of, unless one has been since it last took one or turned.
	static void spin()
	{
		g_pollers.turning[self()] = true;
		uint32_t& since = g_pollers.since[self()];
		const bool news = since != g_pollers.moves;
		ck::observe(news);
		since = g_pollers.moves;
		if (!news) {
			g_pollers.waiting++;
			ck::kernel_wait_above(int(kMoved), g_pollers.told);
			g_pollers.waiting--;
			since = g_pollers.moves;
		}
	}
	static void moved()
	{
		if (g_pollers.turning[self()]) { // it looked, and has changed nothing
			g_pollers.turning[self()] = false;
			return;
		}
		uint32_t& since = g_pollers.since[self()];
		since += since == g_pollers.moves ? 1 : 0; // its own are no news to it
		g_pollers.moves++;
		if (g_pollers.waiting != 0) {
			g_pollers.told++;
			ck::kernel_add(int(kMoved));
		}
	}
	static uint64_t table_frame_alloc()
	{
		return ++g_tables_used <= g_tables.size() ? g_tables_used : 0;
	}
	static void* table_frame(uint64_t n) { return g_tables[n - 1].bytes.data(); }
	static void table_frame_free(uint64_t) {}
	static void table_frame_charge(uint32_t d, std::int64_t n)
	{
		if (g_reaps && d != 0) {
			CheckedWorld::fetch_add(&domain(d).frames_used, uint64_t(n), sync::Order::relaxed);
		}
	}
};

inline sched::ThreadSlot& thread(uint32_t i)
{
	return sched::thread_of(slot(obj::Kind::thread, i));
}
inline kaos::crucible::Frame& frame(uint32_t i)
{
	return reinterpret_cast<kaos::crucible::ThreadContext*>(g_contexts[i - 1].bytes.data())->frame;
}

inline int g_copies_to_fail;
inline uint64_t g_now;

// The machine of a scenario of `Cores`: thread 1 is the one it is about.
struct Machine {
	std::array<sched::SchedCore, kCores> cores;
	std::array<ThreadSlot*, kCores> current;
	std::array<std::int64_t, kCores> seen;
	std::array<kaos_core_load, kCores> loads;
	bool saved;    // thread 1's registers are in its frame
	uint32_t runs; // how often it went on
	// Instead of its end: a thread of the scenario's goes on in user mode.
	void (*goes_on)(uint32_t core, ThreadSlot&);
};
inline Machine g_machine;
constexpr std::int64_t kQuit = 100; // on a core's counter: thread 1 has run

inline kaos_wait_event g_events[kThreads][KAOS_WAITSET_MAX_EVENTS];

template <class M> struct Platform {
	using W = M;
	using Kernel = obj::Kernel<W, kaos::core::object::Kinds<W>>;

	static Kernel& objects()
	{
		static Kernel k;
		return k;
	}
	static obj::KoidBlock& koids(uint32_t core) { return g_koids[core]; }
	static uint64_t now_ns() { return g_now; }
	// `va` is the thread's own events.
	static bool copy_out(uint64_t, const void* from, uint64_t n)
	{
		if (g_copies_to_fail > 0) {
			g_copies_to_fail--;
			return false;
		}
		std::memcpy(g_events[self()], from, n);
		return true;
	}
	static wait::Buckets& wait_buckets()
	{
		static wait::Buckets b{&g_bucket, 1, 0};
		return b;
	}
	static uint64_t* message_words(uint32_t pfn)
	{
		return reinterpret_cast<uint64_t*>(g_messages[pfn - 1].bytes.data());
	}

	// What no scenario reaches.
	static uint64_t context_alloc() { return 0; }
	static void context_free(uint64_t) {}
	static kaos::crucible::ThreadContext* context_at(uint64_t) { return nullptr; }
	static uint64_t context_pfn(uint64_t) { return 0; }
	static uint64_t vlenb() { return 0; }
	static uint64_t vec_alloc() { return 0; }
	static void vec_free(uint64_t) {}
	static uint64_t vec_frames() { return 0; }
	static bool space_create(kaos::crucible::sv::Space&, uint32_t) { return g_reaps; }
	static void space_destroy(kaos::crucible::sv::Space&) {}
	static void charge_frames(uint32_t d, std::int64_t n) { W::table_frame_charge(d, n); }
	static bool unmap_all(DomainSlot&) { return true; }
	static void step_abandon(ThreadSlot&) {}
	static void domain_empty(DomainSlot& d)
	{
		if (g_reaps) {
			sched::Reap<Platform>::kick(d);
		}
	}
	static void write_exit_word(ThreadSlot&) {}
	static void poll(uint32_t) {}

	static sched::SchedCore& sched_core(uint32_t core) { return g_machine.cores[core]; }
	static uint64_t started() { return (uint64_t{1} << kCores) - 1; }
	static void timer_arm(uint64_t) {}
	static void kick(uint32_t core)
	{
		if (ck::current_thread() >= 0) {
			ck::kernel_add(int(kKicks + core));
		}
	}
	static ThreadSlot* current(uint32_t core) { return g_machine.current[core]; }
	static void set_current(uint32_t core, ThreadSlot* t) { g_machine.current[core] = t; }
	static kaos_core_load& load(uint32_t core) { return g_machine.loads[core]; }
	static void save(uint32_t, ThreadSlot& t)
	{
		if (&t == &thread(1)) {
			ck::step("save");
			g_machine.saved = true;
		}
	}
	static void resume(uint32_t core, ThreadSlot& t)
	{
		if (ck::current_thread() >= 0 && g_machine.goes_on != nullptr) {
			g_machine.goes_on(core, t);
			return;
		}
		if (ck::current_thread() < 0 || &t != &thread(1)) {
			return;
		}
		// Woken before it left core 0, it goes on there with nothing saved.
		ck::expect(core == 0 || g_machine.saved, "a thread ran before its core had saved it");
		g_machine.runs++;
		for (uint32_t i = 0; i < kCores; i++) {
			ck::kernel_add(int(kKicks + i), kQuit);
		}
	}
	static bool idle(uint32_t core)
	{
		if (ck::current_thread() < 0) {
			return false;
		}
		const int kicks = int(kKicks + core);
		ck::kernel_wait_above(kicks, g_machine.seen[core]);
		g_machine.seen[core] = ck::kernel_load(kicks);
		if (g_machine.seen[core] >= kQuit) {
			return false;
		}
		sched::Scheduler<Platform>::on_kick(core);
		return true;
	}
};

// The scheduler: who sleeps, and who is woken.
struct Sleepers {
	std::array<bool, kThreads + 1> blocks;    // its last call waits
	std::array<uint64_t, kThreads + 1> armed; // the wait its deadline is for
	std::array<uint32_t, 8> joined;           // an endpoint's queues' threads, in order
	uint32_t joins;
};
inline Sleepers g_sleepers;

template <class P> struct Mini {
	using W = typename P::W;
	static inline std::array<sched::QueueOps, 256> queues{};

	static uint32_t index_of(const ThreadSlot& t) { return P::objects().index_of(t.header); }
	static void register_queue(uint8_t kind, sched::QueueOps ops) { queues[kind] = ops; }
	static void wait_join(ThreadSlot& t, uint64_t ref, uint64_t gen, sched::WaitKind kind,
	                      uint64_t deadline = sched::kNever)
	{
		sched::WaitRecord& r = sched::wait_record(t);
		ck::expect(W::load(&r.blocked_ref, Order::relaxed) == 0, "a thread on two queues");
		r.blocked_gen = gen;
		W::store(&r.blocked_ref, ref, Order::release);
		r.wait_serial += W::serial_kept ? 0 : 1;
		r.wait_kind = kind;
		if (ref >> 56 == uint8_t(obj::Kind::endpoint)) {
			ck::expect(ipc::endpoint_of(slot(obj::Kind::endpoint, uint32_t(ref))).dead == 0,
			           "a thread queued on a dead endpoint");
			g_sleepers.joined[g_sleepers.joins++] = index_of(t);
		}
		if (deadline != sched::kNever && deadline != 0) {
			g_sleepers.armed[index_of(t)] = r.wait_serial;
			if (ck::current_thread() >= 0) {
				ck::kernel_add(int(kSaid));
			}
		}
	}
	static void wait_leave(ThreadSlot& t)
	{
		sched::WaitRecord& r = sched::wait_record(t);
		ck::expect(W::load(&r.blocked_ref, Order::relaxed) != 0,
		           "a thread taken off a queue twice");
		W::store(&r.blocked_ref, 0, Order::release);
		r.wait_serial += W::serial_kept ? 0 : 1;
	}
	static void wake(ThreadSlot& t, sched::WakeHint = sched::WakeHint::None)
	{
		ck::expect(W::load(&sched::wait_record(t).blocked_ref, Order::relaxed) == 0,
		           "a thread woken on a queue");
		ck::kernel_add(int(index_of(t)) - 1);
	}
	static void block(uint32_t, ThreadSlot& t) { g_sleepers.blocks[index_of(t)] = true; }
	static bool ending(const ThreadSlot& t)
	{
		W::fence(Order::seq_cst);
		return (W::load32(&t.orders, Order::acquire) & sched::kDying) != 0;
	}

	// The end of thread `t`'s wait as Scheduler::on_timer and kill have it. The second: true if it
	// was this that took it off its queue.
	static void expire(ThreadSlot& t)
	{
		const uint64_t serial = g_sleepers.armed[index_of(t)];
		const uint64_t ref = W::load(&sched::wait_record(t).blocked_ref, Order::acquire);
		if (ref != 0 && queues[ref >> 56].expire != nullptr) {
			queues[ref >> 56].expire(t, ref, serial);
		}
	}
	static bool kill(ThreadSlot& t)
	{
		(void)W::fetch_or32(&t.orders, sched::kDying, Order::release);
		W::fence(Order::seq_cst);
		const uint64_t ref = W::load(&sched::wait_record(t).blocked_ref, Order::acquire);
		if (ref == 0 || !queues[ref >> 56].unlink(t, ref, sched::Ends::Any)) {
			return false;
		}
		wake(t);
		return true;
	}
};
template <class P> using Cores = sched::Scheduler<P>;

// One address, in both domains: memory 1 until it is mapped anew, then the next one in its slot.
inline uint64_t g_mapped_gen;
inline std::array<uint64_t, kThreads> g_translated; // the memory each thread's last call found
struct OneWord {
	template <class W> struct Of {
		struct WordAt {
			uint32_t index;
			uint64_t gen;
			uint64_t page;
			const uint32_t* word;
		};
		template <class Fn> static uint32_t at_word(DomainSlot& d, uint64_t, Fn&& then)
		{
			WordAt at{};
			{
				const obj::TicketGuard<W> g(&g_space_locks[&d == &domain(1) ? 0 : 1],
				                            obj::kRankSpace);
				at = {1, g_mapped_gen, 0, &g_words[g_mapped_gen == 1 ? 0 : 2]};
				g_translated[self()] = at.gen;
				if constexpr (!W::space_unlocked) {
					return then(at);
				}
			}
			return then(at);
		}
	};
};

// ---- What the scenarios are made of
// ------------------------------------------------------------------

template <class W, template <class> class Sched = Mini, template <class> class Plat = Platform>
struct Kit {
	using P = Plat<W>;
	using S = Sched<P>;
	using Wait = wait::Wait<P, S>;
	using Bell = wait::Doorbell<P, S>;
	using Addr = wait::AddrWait<P, S, OneWord::Of<W>>;
	using Ipc = ipc::Ipc<P, S>;
	using Kernel = typename P::Kernel;
	using Pinned = typename Kernel::Pinned;

	struct Name { // one incarnation
		obj::Kind kind{};
		uint32_t index = 0;
		uint64_t gen = 0;
	};

	static Kernel& k() { return P::objects(); }
	static obj::ObjectHeader& at(const Name& n) { return slot(n.kind, n.index); }
	static wait::SignalSlot& sig(const Name& n) { return wait::signal_of(at(n)); }
	static wait::WaitSetSlot& set(const Name& n) { return wait::set_of(at(n)); }

	static void reset()
	{
		for (Arena& a : g_arenas) {
			const std::size_t bytes = std::size_t{a.slots} * a.slot_bytes;
			std::memset(a.memory->bytes.data(), 0, bytes);
			a.desc = {};
			a.desc.kind = uint8_t(a.kind);
			a.desc.slot_bytes = a.slot_bytes;
			a.desc.capacity = a.slots;
			a.desc.base = reinterpret_cast<uint64_t>(a.memory->bytes.data());
			k().arenas[a.desc.kind] = &a.desc;
		}
		std::memset(g_contexts.data(), 0, sizeof(g_contexts));
		std::memset(g_tables.data(), 0, sizeof(g_tables));
		g_tables_used = 0;
		g_reclaim = {};
		g_koids = {};
		g_bucket = {};
		g_space_locks = {};
		g_seen = {};
		std::memset(g_messages.data(), 0, sizeof(g_messages));
		g_machine = {};
		g_pollers = {};
		g_sleepers = {};
		g_setup_core = 0;
		g_now = 1000;
		g_words = {};
		g_frame_freed = false;
		g_mapped_gen = 1;
		g_translated = {};
		g_copies_to_fail = 0;
		g_reaps = false;
		std::memset(g_events, 0, sizeof(g_events));
		g_locks = {};
		k().reclaim = g_reclaim.data();
		k().cores = kThreads;
		k().koids = {};
		if constexpr (requires { S::init(); }) {
			S::init();
		}
		Wait::init();
		Bell::init();
		Addr::init();
		Ipc::init();
		g_locks.add(&g_bucket.lock);
		for (const uint32_t& l : g_space_locks) {
			g_locks.add(&l);
		}
		for (uint32_t i = 1; i <= kThreads; i++) {
			ThreadSlot& t = thread(i);
			t.ctx_va = reinterpret_cast<uint64_t>(g_contexts[i - 1].bytes.data());
			t.header.meta = obj::make_meta(uint8_t(obj::Kind::thread), 0);
			t.domain = 1;
			sched::ipc_of(t).msg_pfn = i;
		}
		for (const obj::Kind kind :
		     {obj::Kind::signal, obj::Kind::wait_set, obj::Kind::doorbell, obj::Kind::endpoint}) {
			for (uint32_t i = 1; i < 3; i++) {
				g_locks.add(&slot(kind, i).lock);
			}
		}
		for (uint32_t i = 1; i <= kTokens; i++) {
			g_locks.add(&slot(obj::Kind::reply_token, i).lock);
		}
		if constexpr (requires { S::core_init(0); }) {
			for (uint32_t c = 0; c < kCores; c++) {
				S::core_init(c);
				g_locks.add(&g_machine.cores[c].core_lock);
				g_locks.add(&g_machine.cores[c].deadline_lock);
				g_locks.add(&thread(c + 1).lock);
			}
			g_locks.add(&sched::context_of(slot(obj::Kind::sched_context, 1)).ctx_lock);
			machine();
		}
		(void)obj::table_init<W>(table());
	}
	static obj::CapTable& table() { return domain(1).table; }

	// Threads 1 and 2, on cores 0 and 1 and with one context. The second stays on its core.
	static void machine()
	{
		kaos_sched_config cfg{};
		cfg.kind = KAOS_SCHED_TIMESHARE;
		cfg.priority = 37;
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		(void)k().make(
		    uint8_t(obj::Kind::sched_context), 0,
		    [&](obj::ObjectHeader& h) {
			    sched::context_init(sched::context_of(h), cfg, 10'000'000, g_now, 0);
		    },
		    0, g_koids[0], 1, o, gen);
		for (uint32_t c = 0; c < kCores; c++) {
			g_setup_core = c;
			(void)k().make(
			    uint8_t(obj::Kind::thread), 0,
			    [&](obj::ObjectHeader& h) {
				    ThreadSlot& t = sched::thread_of(h);
				    t.sched = 1;
				    t.tflags = c == 0 ? uint8_t(0) : sched::kPinned;
				    t.core = uint16_t(c);
				    t.state = sched::State::Created;
			    },
			    0, g_koids[c], 1, o, gen);
			ck::expect(o == &thread(c + 1).header && S::start(thread(c + 1)) == obj::Status::ok,
			           "no thread");
			S::schedule(c);
			if (g_machine.current[c] != &thread(c + 1)) {
				std::abort();
			}
		}
		g_setup_core = 0;
	}

	// An object with one reference and nothing in it; its one handle will have `rights`.
	static Name make(obj::Kind kind, uint32_t rights = 0, uint32_t owner = 0)
	{
		obj::ObjectHeader* o = nullptr;
		Name n{.kind = kind};
		const obj::Status s = k().make(
		    uint8_t(kind), owner,
		    [&](obj::ObjectHeader& h) {
			    const uint32_t bytes = k().arena(uint8_t(kind))->slot_bytes;
			    std::memset(reinterpret_cast<std::byte*>(&h) + obj::kHeaderBytes, 0,
				            bytes - obj::kHeaderBytes);
		    },
		    rights, g_koids[self()], 1, o, n.gen);
		ck::expect(s == obj::Status::ok, "no room for an object");
		if (o == nullptr) {
			std::abort();
		}
		n.index = k().index_of(*o);
		return n;
	}
	// A bell for bit 0 of `s`, with one ringer and its manager.
	static Name bell(const Name& s)
	{
		Pinned p;
		if (!pin(s, p)) {
			std::abort();
		}
		uint64_t manager = 0, ringer = 0;
		const obj::Status st = Bell::create(0, 0, p, 1, table(), manager, ringer);
		obj::Resolved r{};
		(void)obj::resolve<W>(table(), manager, 0, 0, r);
		ck::expect(st == obj::Status::ok, "no bell");
		return {obj::Kind::doorbell, r.index, r.gen};
	}
	static bool pin(const Name& n, Pinned& p)
	{
		obj::Resolved r{};
		r.kind = uint8_t(n.kind);
		r.index = n.index;
		r.gen = n.gen;
		return k().pin_named(r, p) == obj::Status::ok;
	}
	static uint32_t watch(const Name& w, const Name& src, uint64_t mask, uint64_t cookie)
	{
		Pinned a, b;
		if (!pin(w, a) || !pin(src, b)) {
			return KAOS_REVOKED;
		}
		return mask != 0 ? Wait::watch(self(), a, b, mask, cookie) : Wait::unwatch(a, b);
	}
	static void raise(const Name& s, uint64_t bits)
	{
		Pinned p;
		if (pin(s, p)) {
			(void)Wait::raise(sig(s), bits);
		}
	}
	static uint32_t ring(const Name& b)
	{
		Pinned p;
		return pin(b, p) ? Bell::ring(wait::doorbell_of(at(b))) : uint32_t{KAOS_REVOKED};
	}
	// The end of a ringer's handle.
	static void drop_ringer(const Name& b) { k().release_named(at(b), b.gen, true); }
	// The end of an object, all of it by this thread.
	static void destroy(const Name& n)
	{
		k().destroy(at(n), n.gen);
		reap();
	}
	// What this core's reclaim thread has to do.
	static void reap()
	{
		while (k().reclaim_pending(self())) {
			(void)k().reclaim_run_one(self());
		}
	}

	// ---- Handles in the one table, and the IPC calls
	// A handle for the reference `make` left, and a copy of one.
	static uint64_t handle(const Name& n, uint32_t rights)
	{
		uint64_t h = 0;
		if (k().install(table(), at(n), n.gen, rights, false, h) != obj::Status::ok) {
			std::abort();
		}
		return h;
	}
	static uint64_t copy(uint64_t of, uint32_t rights)
	{
		uint64_t h = 0;
		if (k().cap_copy(table(), of, rights, 0, h) != obj::Status::ok) {
			std::abort();
		}
		return h;
	}
	static void close(uint64_t h)
	{
		ck::expect(k().cap_close(table(), h, false) == obj::Status::ok, "a close failed");
		reap();
	}
	// Thread `t` enters the kernel. True: it sleeps, or its wake came before it could.
	static bool enter(uint32_t t, uint64_t number, uint64_t a0, uint64_t a1, uint64_t a2 = 0,
	                  uint64_t a3 = 0, uint64_t a4 = 0)
	{
		kaos::crucible::Frame& f = frame(t);
		f.x[kaos::crucible::rv64::reg(17)] = number;
		const std::array<uint64_t, 5> a{a0, a1, a2, a3, a4};
		for (uint32_t i = 0; i < a.size(); i++) {
			kaos::crucible::frame_arg(f, i) = a[i];
		}
		g_sleepers.blocks[t] = false;
		Ipc::enter(self(), thread(t), f);
		return g_sleepers.blocks[t];
	}
	// This model thread's call, and its answer.
	template <class... A> static uint64_t ipc(uint64_t number, A... a)
	{
		const uint32_t me = self();
		const bool waits = enter(me + 1, number, a...);
		reap();
		if (waits) {
			sleep();
		}
		return answer(0);
	}
	static void sleep()
	{
		const uint32_t me = self();
		ck::kernel_wait_above(int(me), g_seen[me]);
		g_seen[me]++;
	}
	static uint64_t answer(unsigned i)
	{
		return kaos::crucible::frame_result(frame(self() + 1), i);
	}

	// Makes a call until it has its answer. `make` gives a status, or kWaits.
	template <class Fn> static uint64_t call(Fn&& make, uint64_t* r1 = nullptr)
	{
		const uint32_t me = self();
		for (;;) {
			const uint64_t s = make();
			if (s != wait::kWaits) {
				return s;
			}
			ck::kernel_wait_above(int(me), g_seen[me]);
			g_seen[me]++;
			kaos::crucible::Frame& f = frame(me + 1);
			if ((f.flags & FLAG_REWOUND) != 0) {
				f.flags = 0;
				continue;
			}
			if (r1 != nullptr) {
				*r1 = kaos::crucible::frame_result(f, 1);
			}
			return kaos::crucible::frame_result(f, 0);
		}
	}
	static uint64_t take(const Name& s, uint64_t mask, uint64_t& bits)
	{
		return call(
		    [&]() -> uint64_t {
			    Pinned p;
			    if (!pin(s, p)) {
				    return KAOS_REVOKED;
			    }
			    return Wait::signal_wait(thread(self() + 1), p, mask, 0, bits);
		    },
		    &bits);
	}
	// How many events there are, in g_events[self()]; 0 if it failed with `status`.
	static uint32_t gather(const Name& w, uint64_t deadline, uint64_t& status)
	{
		uint32_t n = 0;
		status = call([&]() -> uint64_t {
			Pinned p;
			if (!pin(w, p)) {
				return KAOS_REVOKED;
			}
			return Wait::set_wait(thread(self() + 1), p, 0, 2, deadline, n);
		});
		return status == KAOS_OK ? n : 0;
	}

	static uint32_t slots_out(obj::Kind kind)
	{
		const obj::ArenaDesc& a = *k().arena(uint8_t(kind));
		return a.hwm - 1 - a.free_count;
	}
};

template <class T> Region words(T& at, std::size_t bytes, const char* name)
{
	return Region{std::as_writable_bytes(std::span(&at, 1)).subspan(0, bytes), -1, false, name};
}

// The full run's own bound where the models are large: unbounded, they may not end.
constexpr uint8_t kFullBound = 3;

using Kinds = std::initializer_list<std::pair<obj::Kind, uint32_t>>; // and how many of each
inline Model model(const char* name, const Kinds& kinds)
{
	Model m;
	m.name = name;
	m.regions = {words(g_locks.word, sizeof(g_locks.word), "locks"),
	             words(domain(1).table.lock, 8, "table")};
	for (const auto& [kind, n] : kinds) {
		for (uint32_t i = 1; i <= n; i++) {
			m.regions.push_back(words(slot(kind, i), sizeof(obj::ObjectHeader), "object"));
		}
		for (Arena& a : g_arenas) {
			if (a.kind == kind) {
				m.regions.push_back(words(a.desc.lock, 8, "arena"));
			}
		}
	}
	m.counters = int(kMoved + 1);
	return m;
}

using Why = std::optional<std::string>;
inline Why unfinished(std::span<const bool> done)
{
	for (const bool d : done) {
		if (!d) {
			return "stranded: a thread sleeps for ever";
		}
	}
	return std::nullopt;
}
// Woken as often as it slept.
inline Why wakes(std::span<const std::int64_t> counters)
{
	for (uint32_t i = 0; i < kThreads; i++) {
		if (counters[i] != g_seen[i]) {
			return "a wake too many";
		}
	}
	return std::nullopt;
}
inline Why settled(std::span<const bool> done, std::span<const std::int64_t> counters)
{
	Why w = unfinished(done);
	return w ? w : wakes(counters);
}

} // namespace kaos::model::kit
