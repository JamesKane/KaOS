// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.9 §8.2's models: signals, wait sets, doorbells and address waits as the kernel has them,
// on its object kernel; with them LLD-02.2's `ipc.readable-lost` on its call path, LLD-02.8's
// `obj.doorbell-last-ringer`, and rings that sleep on real signals.
//
// A model thread is a user thread that makes calls. It blocks on its own counter, which `Mini`, a
// scheduler of nothing else, raises when the kernel wakes it; a wake too many or on a queue still
// is an error. What waits for an answer finds it in its frame, or makes its call again.
//
// The model's words are the locks, the object headers, the words address waits look at and the
// rings. What the locks cover is plain: it follows from their order.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ipc/ipc.hpp>
#include <kaos/ring/ring.hpp>
#include <memory>
#include <wait/addr.hpp>
#include <wait/doorbell.hpp>

namespace {

namespace ck = kaos::check;
namespace ipc = kaos::core::ipc;
namespace obj = kaos::object;
namespace ring = kaos::ring;
namespace sched = kaos::core::sched;
namespace wait = kaos::core::wait;
using ck::CheckedWorld;
using ck::Model;
using ck::Region;
using ck::Result;
using kaos::core::object::DomainSlot;
using kaos::model::Case;
using kaos::sync::Order;
using sched::ThreadSlot;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

constexpr uint32_t kThreads = 7, kSlots = 4;    // slot 0 is never issued
constexpr uint32_t kReclaim = kThreads;         // counters: the threads', the reclaim threads'
constexpr uint32_t kSaid = kReclaim + kThreads; // and one for the scenarios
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
std::array<Page, 3> g_thread_slots;
std::array<Page, 1> g_signals, g_sets, g_registrations, g_bells, g_endpoints, g_tokens;
std::array<Page, 2> g_domains;
std::array<Page, kThreads> g_contexts;
std::array<Page, 8> g_tables;
uint32_t g_tables_used;

template <class Slot> constexpr uint32_t bytes_of = uint32_t(sizeof(Slot));
std::array<Arena, 8> g_arenas{{
    {obj::Kind::thread, bytes_of<ThreadSlot>, kThreads + 1, g_thread_slots.data(), {}},
    {obj::Kind::signal, bytes_of<wait::SignalSlot>, kSlots, g_signals.data(), {}},
    {obj::Kind::wait_set, bytes_of<wait::WaitSetSlot>, kSlots, g_sets.data(), {}},
    {obj::Kind::registration, bytes_of<wait::RegistrationSlot>, kSlots, g_registrations.data(), {}},
    {obj::Kind::doorbell, bytes_of<wait::DoorbellSlot>, kSlots, g_bells.data(), {}},
    {obj::Kind::endpoint, bytes_of<ipc::EndpointSlot>, kSlots, g_endpoints.data(), {}},
    {obj::Kind::reply_token, obj::kHeaderBytes, kThreads + 1, g_tokens.data(), {}},
    {obj::Kind::domain, bytes_of<DomainSlot>, 3, g_domains.data(), {}},
}};
static_assert(sizeof(ThreadSlot) * (kThreads + 1) <= sizeof(g_thread_slots) &&
              sizeof(DomainSlot) * 3 <= sizeof(g_domains));

std::array<obj::ReclaimQueue, kThreads + 1> g_reclaim;
std::array<obj::KoidBlock, kThreads + 1> g_koids;
wait::WaitBucket g_bucket;
std::array<uint32_t, 2> g_space_locks;     // the domains'
std::array<std::int64_t, kThreads> g_seen; // a thread's own count of its wakes

// Every 32-bit lock's word in the model, by the lock's address; entered in `reset`.
struct Locks {
	std::array<uint64_t, 24> word;
	std::array<const uint32_t*, 24> of;
	uint32_t count;

	void add(const uint32_t* p) { of[count++] = p; }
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
Locks g_locks;

obj::ObjectHeader& slot(obj::Kind kind, uint32_t i)
{
	for (const Arena& a : g_arenas) {
		if (a.kind == kind) {
			return *reinterpret_cast<obj::ObjectHeader*>(a.memory->bytes.data() +
			                                             std::size_t{i} * a.slot_bytes);
		}
	}
	std::abort();
}
DomainSlot& domain(uint32_t i)
{
	return kaos::core::object::domain_of(slot(obj::Kind::domain, i));
}
uint32_t self() // the model thread, which is the kernel's thread self() + 1 and a core
{
	const int t = ck::current_thread();
	return t >= 0 ? uint32_t(t) : 0;
}

// ---- The world and its platform
// --------------------------------------------------------------------

struct Flaws {
	wait::WaitFlaws wait{};
	wait::BellFlaws bell{};
	wait::AddrFlaws addr{};
	ipc::IpcFlaws ipc{};
	bool space_unlocked = false; // an address is translated, and its space let go
};

bool g_frame_freed;                         // the first memory's frame
alignas(8) std::array<uint32_t, 4> g_words; // word 0: the first memory's; 2: the second's

template <Flaws F> struct World : CheckedWorld {
	static constexpr wait::WaitFlaws wait_flaws = F.wait;
	static constexpr wait::BellFlaws bell_flaws = F.bell;
	static constexpr wait::AddrFlaws addr_flaws = F.addr;
	static constexpr ipc::IpcFlaws ipc_flaws = F.ipc;
	static constexpr bool space_unlocked = F.space_unlocked;
	static constexpr uint32_t wake_units = 2;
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
	static void lock32(uint32_t* p) { CheckedWorld::lock(g_locks.find(p)); }
	static void unlock32(uint32_t* p) { CheckedWorld::unlock(g_locks.find(p)); }
	static uint64_t table_frame_alloc()
	{
		return ++g_tables_used <= g_tables.size() ? g_tables_used : 0;
	}
	static void* table_frame(uint64_t n) { return g_tables[n - 1].bytes.data(); }
	static void table_frame_free(uint64_t) {}
};

sched::ThreadSlot& thread(uint32_t i)
{
	return sched::thread_of(slot(obj::Kind::thread, i));
}
kaos::crucible::Frame& frame(uint32_t i)
{
	return reinterpret_cast<kaos::crucible::ThreadContext*>(g_contexts[i - 1].bytes.data())->frame;
}

int g_copies_to_fail;
kaos_wait_event g_events[kThreads][KAOS_WAITSET_MAX_EVENTS];

template <class M> struct Platform {
	using W = M;
	using Kernel = obj::Kernel<W, kaos::core::object::Kinds<W>>;

	static Kernel& objects()
	{
		static Kernel k;
		return k;
	}
	static obj::KoidBlock& koids(uint32_t core) { return g_koids[core]; }
	static uint64_t now_ns() { return 1000; }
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
	static uint64_t* message_words(uint32_t) { return nullptr; }

	// What no scenario reaches.
	static uint64_t context_alloc() { return 0; }
	static void context_free(uint64_t) {}
	static kaos::crucible::ThreadContext* context_at(uint64_t) { return nullptr; }
	static uint64_t context_pfn(uint64_t) { return 0; }
	static uint64_t vlenb() { return 0; }
	static uint64_t vec_alloc() { return 0; }
	static void vec_free(uint64_t) {}
	static uint64_t vec_frames() { return 0; }
	static bool space_create(kaos::crucible::sv::Space&, uint32_t) { return false; }
	static void space_destroy(kaos::crucible::sv::Space&) {}
	static void charge_frames(uint32_t, std::int64_t) {}
	static bool unmap_all(DomainSlot&) { return true; }
	static void step_abandon(ThreadSlot&) {}
	static void domain_empty(DomainSlot&) {}
	static void write_exit_word(ThreadSlot&) {}
	static void poll(uint32_t) {}
	static sched::SchedCore& sched_core(uint32_t)
	{
		static sched::SchedCore c;
		return c;
	}
	static uint64_t started() { return 1; }
	static void timer_arm(uint64_t) {}
	static void kick(uint32_t) {}
	static ThreadSlot* current(uint32_t) { return nullptr; }
	static void set_current(uint32_t, ThreadSlot*) {}
	static kaos_core_load& load(uint32_t)
	{
		static kaos_core_load l;
		return l;
	}
	static void save(uint32_t, ThreadSlot&) {}
	static void resume(uint32_t, ThreadSlot&) {}
	static bool idle(uint32_t) { return false; }
};

// The scheduler: who sleeps, and who is woken.
template <class P> struct Mini {
	static inline std::array<sched::QueueOps, 256> queues{};

	static void register_queue(uint8_t kind, sched::QueueOps ops) { queues[kind] = ops; }
	static void wait_join(ThreadSlot& t, uint64_t ref, uint64_t gen, sched::WaitKind kind,
	                      uint64_t = 0)
	{
		sched::WaitRecord& r = sched::wait_record(t);
		ck::expect(r.blocked_ref == 0, "a thread on two queues");
		r.blocked_ref = ref;
		r.blocked_gen = gen;
		r.wait_serial++;
		r.wait_kind = kind;
	}
	static void wait_leave(ThreadSlot& t)
	{
		sched::WaitRecord& r = sched::wait_record(t);
		ck::expect(r.blocked_ref != 0, "a thread taken off a queue twice");
		r.blocked_ref = 0;
		r.wait_serial++;
	}
	static void wake(ThreadSlot& t, sched::WakeHint = sched::WakeHint::None)
	{
		ck::expect(sched::wait_record(t).blocked_ref == 0, "a thread woken on a queue");
		ck::kernel_add(int(P::objects().index_of(t.header)) - 1);
	}
	static void block(uint32_t, ThreadSlot&) {}
	static bool ending(const ThreadSlot&) { return false; }
};

// One address, in both domains: memory 1 until it is mapped anew, then the next one in its slot.
uint64_t g_mapped_gen;
std::array<uint64_t, kThreads> g_translated; // the memory each thread's last call found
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

template <class W> struct Kit {
	using P = Platform<W>;
	using S = Mini<P>;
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
		g_words = {};
		g_frame_freed = false;
		g_mapped_gen = 1;
		g_translated = {};
		g_copies_to_fail = 0;
		std::memset(g_events, 0, sizeof(g_events));
		g_locks = {};
		k().reclaim = g_reclaim.data();
		k().cores = kThreads;
		k().koids = {};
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
		}
		for (const obj::Kind kind :
		     {obj::Kind::signal, obj::Kind::wait_set, obj::Kind::doorbell, obj::Kind::endpoint}) {
			for (uint32_t i = 1; i < 3; i++) {
				g_locks.add(&slot(kind, i).lock);
			}
		}
		for (uint32_t i = 1; i < 3; i++) {
			g_locks.add(&slot(obj::Kind::reply_token, i).lock);
		}
		(void)obj::table_init<W>(table());
	}
	static obj::CapTable& table() { return domain(1).table; }

	// An object with one reference and nothing in it.
	static Name make(obj::Kind kind)
	{
		obj::ObjectHeader* o = nullptr;
		Name n{.kind = kind};
		const obj::Status s = k().make(
		    uint8_t(kind), 0,
		    [&](obj::ObjectHeader& h) {
			    const uint32_t bytes = k().arena(uint8_t(kind))->slot_bytes;
			    std::memset(reinterpret_cast<std::byte*>(&h) + obj::kHeaderBytes, 0,
				            bytes - obj::kHeaderBytes);
		    },
		    0, g_koids[self()], 1, o, n.gen);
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
		while (k().reclaim_pending(self())) {
			(void)k().reclaim_run_one(self());
		}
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
Model model(const char* name, const Kinds& kinds)
{
	Model m;
	m.name = name;
	m.regions = {words(g_locks.word, sizeof(g_locks.word), "locks")};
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
	m.counters = int(kSaid) + 1;
	return m;
}

using Why = std::optional<std::string>;
Why unfinished(std::span<const bool> done)
{
	for (const bool d : done) {
		if (!d) {
			return "stranded: a thread sleeps for ever";
		}
	}
	return std::nullopt;
}
// Woken as often as it slept.
Why wakes(std::span<const std::int64_t> counters)
{
	for (uint32_t i = 0; i < kThreads; i++) {
		if (counters[i] != g_seen[i]) {
			return "a wake too many";
		}
	}
	return std::nullopt;
}
Why settled(std::span<const bool> done, std::span<const std::int64_t> counters)
{
	Why w = unfinished(done);
	return w ? w : wakes(counters);
}

using K = obj::Kind;

// ---- Signals
// ---------------------------------------------------------------------------------------

template <class W> Result raise_vs_wait()
{
	using T = Kit<W>;
	static typename T::Name s;
	static uint64_t got;
	Model m = model("sig.raise-vs-wait", {{K::signal, 1}});
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		got = 0;
	};
	m.threads = {[] { T::raise(s, 3); },
	             [] { ck::expect(T::take(s, 1, got) == KAOS_OK, "a wait failed"); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why w = settled(done, c)) {
			return w;
		}
		return got == 1 && T::sig(s).bits == 2 ? Why{} : Why{"a bit lost, or there twice"};
	};
	return ck::check(m);
}

template <class W> Result two_waiters()
{
	using T = Kit<W>;
	static typename T::Name s;
	static std::array<uint64_t, 3> got;
	Model m = model("sig.two-waiters", {{K::signal, 1}});
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		got = {};
	};
	m.threads = {[] { T::raise(s, 1); }, [] { (void)T::take(s, 1, got[1]); },
	             [] { (void)T::take(s, 1, got[2]); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (done[1] && done[2]) {
			return "one raise was taken twice";
		}
		if (!done[0] || (!done[1] && !done[2]) || T::sig(s).bits != 0 || T::sig(s).nwaiters != 1) {
			return "a raise was lost";
		}
		return wakes(c);
	};
	return ck::check(m);
}

// ---- Wait sets
// -------------------------------------------------------------------------------------

template <class W> Result post_vs_wait()
{
	using T = Kit<W>;
	static typename T::Name s, w;
	static uint64_t got;
	Model m = model("ws.post-vs-wait", {{K::signal, 1}, {K::wait_set, 1}, {K::registration, 1}});
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		w = T::make(K::wait_set);
		(void)T::watch(w, s, 3, 1);
		got = 0;
	};
	m.threads = {[] {
		             T::raise(s, 1);
		             T::raise(s, 2);
	             },
	             [] {
		             while (got != 3) {
			             uint64_t st = 0;
			             ck::expect(T::gather(w, 0, st) == 1, "a wait without an event");
			             ck::expect((got & g_events[1][0].bits) == 0, "an event told twice");
			             got |= g_events[1][0].bits;
		             }
	             }};
	m.final = settled;
	return ck::check(m);
}

template <class W> Result watch_vs_raise()
{
	using T = Kit<W>;
	static typename T::Name s, w;
	Model m = model("ws.watch-vs-raise", {{K::signal, 1}, {K::wait_set, 1}, {K::registration, 1}});
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		w = T::make(K::wait_set);
	};
	m.threads = {[] { T::raise(s, 1); },
	             [] {
		             ck::expect(T::watch(w, s, 1, 7) == KAOS_OK, "no watch");
		             uint64_t st = 0;
		             ck::expect(T::gather(w, 0, st) == 1 && g_events[1][0].cookie == 7 &&
					                g_events[1][0].bits == 1,
					            "a wrong event");
	             }};
	m.final = settled;
	return ck::check(m);
}

// The registration's slot is another's at once.
template <class W> Result unwatch_vs_post()
{
	using T = Kit<W>;
	static typename T::Name s, other, w;
	Model m = model("ws.unwatch-vs-post", {{K::signal, 2}, {K::wait_set, 1}, {K::registration, 2}});
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		other = T::make(K::signal);
		w = T::make(K::wait_set);
		(void)T::watch(w, s, 1, 1);
	};
	m.threads = {[] { T::raise(s, 1); },
	             [] {
		             ck::expect(T::watch(w, s, 0, 0) == KAOS_OK, "no unwatch");
		             ck::expect(T::watch(w, other, 1, 2) == KAOS_OK, "no watch");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		if (T::set(w).ready_head != 0) {
			return "a post reached another's registration";
		}
		return T::slots_out(K::registration) == 1 ? Why{} : Why{"a registration was lost"};
	};
	return ck::check(m);
}

template <class W> Result source_death()
{
	using T = Kit<W>;
	static typename T::Name s, w;
	Model m = model("ws.source-death", {{K::signal, 1}, {K::wait_set, 1}, {K::registration, 1}});
	m.regions.push_back(words(g_reclaim[0].lock, 8, "reclaim"));
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		w = T::make(K::wait_set);
		(void)T::watch(w, s, 1, 7);
	};
	m.threads = {[] { T::destroy(s); },
	             [] {
		             uint64_t st = 0;
		             ck::expect(T::gather(w, 0, st) == 1 && g_events[1][0].cookie == 7 &&
					                g_events[1][0].flags == KAOS_WAIT_EVENT_DEAD,
					            "a wrong last event");
		             ck::expect(T::gather(w, 1, st) == 0 && st == KAOS_WOULD_BLOCK,
					            "an event after the last");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		return T::slots_out(K::registration) == 0 && T::set(w).reg_count == 0
		           ? Why{}
				   : Why{"a registration was lost"};
	};
	return ck::check(m);
}

// A set and a source of it end at once: the set leaves the source's list to the source, whose
// registration's slot is another's as soon as both have let go of it.
template <class W> Result unwatch_vs_death()
{
	using T = Kit<W>;
	static typename T::Name s, w, other, next;
	Model m =
	    model("ws.unwatch-vs-death", {{K::signal, 2}, {K::wait_set, 2}, {K::registration, 2}});
	m.regions.push_back(words(g_reclaim[0].lock, 8, "reclaim"));
	m.regions.push_back(words(g_reclaim[1].lock, 8, "reclaim"));
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		other = T::make(K::signal);
		w = T::make(K::wait_set);
		next = T::make(K::wait_set);
		(void)T::watch(w, s, 1, 7);
	};
	m.threads = {[] { T::destroy(s); },
	             [] {
		             T::destroy(w);
		             ck::expect(T::watch(next, other, 1, 9) == KAOS_OK, "no watch");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		if (T::slots_out(K::registration) != 1 || T::slots_out(K::signal) != 1 ||
		    T::slots_out(K::wait_set) != 1) {
			return "an object was lost";
		}
		const obj::ObjectHeader& r = slot(K::registration, T::set(next).reg_head);
		return T::set(next).ready_head == 0 && ck::peek(&r.refs) % (uint64_t{1} << 32) == 2
		           ? Why{}
				   : Why{"a dying source took another's registration"};
	};
	return ck::check(m);
}

template <class W> Result copy_fail()
{
	using T = Kit<W>;
	static typename T::Name s, w;
	static uint64_t got;
	Model m =
	    model("ws.copy-fail-requeue", {{K::signal, 1}, {K::wait_set, 1}, {K::registration, 1}});
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		w = T::make(K::wait_set);
		(void)T::watch(w, s, 3, 1);
		T::raise(s, 1);
		g_copies_to_fail = 1;
		got = 0;
	};
	m.threads = {[] { T::raise(s, 2); },
	             [] {
		             uint64_t st = 0;
		             ck::expect(T::gather(w, 0, st) == 0 && st == KAOS_BAD_ADDRESS,
					            "a copy that did not fail");
		             while (got != 3) {
			             (void)T::gather(w, 0, st);
			             got |= g_events[1][0].bits;
		             }
	             }};
	m.final = settled;
	return ck::check(m);
}

// ---- Doorbells
// -------------------------------------------------------------------------------------

constexpr std::initializer_list<std::pair<K, uint32_t>> kBellKinds = {
    {K::signal, 1}, {K::wait_set, 1}, {K::registration, 1}, {K::doorbell, 1}};

template <class W, bool kLate> Result peer_gone()
{
	using T = Kit<W>;
	static typename T::Name s, w, b;
	Model m = model(kLate ? "db.late-watch" : "db.peer-gone-vs-sleeper", kBellKinds);
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		w = T::make(K::wait_set);
		b = T::bell(s);
	};
	m.threads = {[] {
		             T::drop_ringer(b);
		             ck::kernel_add(kSaid);
	             },
	             [] {
		             if (kLate) {
			             ck::kernel_wait_above(kSaid, 0);
		             }
		             ck::expect(T::watch(w, b, KAOS_WS_PEER_GONE, 7) == KAOS_OK, "no watch");
		             uint64_t st = 0;
		             ck::expect(T::gather(w, 0, st) == 1 &&
					                g_events[1][0].bits == KAOS_WS_PEER_GONE,
					            "a wrong event");
	             }};
	m.final = settled;
	return ck::check(m);
}

template <class W> Result last_ringer()
{
	using T = Kit<W>;
	static typename T::Name s, w, b;
	Model m = model("obj.doorbell-last-ringer", kBellKinds);
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		w = T::make(K::wait_set);
		b = T::bell(s);
		(void)T::k().add_ref(T::at(b)); // a second ringer
		(void)T::k().side_add(T::at(b));
		(void)T::watch(w, b, KAOS_WS_PEER_GONE, 7);
	};
	m.threads = {[] {
		             ck::expect(T::ring(b) == KAOS_OK, "a ring");
		             T::drop_ringer(b);
	             },
	             [] { T::drop_ringer(b); },
	             [] {
		             uint64_t st = 0;
		             ck::expect(T::gather(w, 0, st) == 1 &&
					                g_events[2][0].bits == KAOS_WS_PEER_GONE,
					            "a wrong event");
		             ck::expect(wait::doorbell_of(T::at(b)).side == 0, "told with a ringer left");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		return T::set(w).ready_head == 0 && T::sig(s).bits == 1 ? Why{} : Why{"told twice"};
	};
	return ck::check(m);
}

template <class W> Result ring_vs_death()
{
	using T = Kit<W>;
	static typename T::Name s, b, next;
	static uint32_t status;
	Model m = model("db.ring-vs-signal-death", {{K::signal, 2}, {K::doorbell, 1}});
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		b = T::bell(s);
		status = 0;
	};
	m.threads = {[] { status = T::ring(b); },
	             [] {
		             T::destroy(s);
		             next = T::make(K::signal);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		if (T::sig(next).bits != 0) {
			return "a bell rang another signal";
		}
		return status == KAOS_OK || status == KAOS_DEAD ? Why{} : Why{"a ring's status"};
	};
	return ck::check(m);
}

// ---- Rings that sleep on them
// ------------------------------------------------------------------------

constexpr std::size_t kRingBytes = ring::layout::slots + 8;
struct alignas(128) RingMemory {
	std::array<std::byte, (kRingBytes + 127) / 128 * 128> bytes;
};
RingMemory g_producer, g_consumer;
uint64_t g_received;

template <class W> void ring_regions(Model& m)
{
	m.regions.push_back(Region{{g_producer.bytes.data(), kRingBytes}, 0, false, "producer"});
	m.regions.push_back(Region{{g_consumer.bytes.data(), kRingBytes}, 1, false, "consumer"});
}
template <class W> void ring_reset()
{
	std::memset(g_producer.bytes.data(), 0, sizeof(g_producer));
	std::memset(g_consumer.bytes.data(), 0, sizeof(g_consumer));
	ring::Producer<W>::format(g_producer.bytes.data(), kRingBytes, 8, 1, 1);
	ring::Consumer<W>::format(g_consumer.bytes.data(), kRingBytes);
	g_received = 0;
}
template <class W> auto producer()
{
	auto r = ring::Producer<W>::attach(g_producer.bytes.data(), kRingBytes, g_consumer.bytes.data(),
	                                   kRingBytes, 8, 1);
	if (!r) {
		std::abort(); // it was formatted just now
	}
	return *r;
}
template <class W> auto consumer()
{
	auto r = ring::Consumer<W>::attach(g_consumer.bytes.data(), kRingBytes, g_producer.bytes.data(),
	                                   kRingBytes, 8, 1);
	if (!r) {
		std::abort(); // it was formatted just now
	}
	return *r;
}

// s1's full ring of one slot, each side asleep in signal_wait. No sample of the bell is needed
// before the sleep: a ring that comes first stays in the signal. `kEdge`: a bell that wakes only
// who sleeps already.
template <class W, bool kEdge> Result sticky_bell()
{
	using T = Kit<W>;
	static typename T::Name news, room;
	constexpr uint64_t kEntries = 2;
	static constexpr auto sleep = [](const typename T::Name& s, int edge) {
		if constexpr (kEdge) {
			ck::kernel_wait_above(edge, ck::kernel_load(edge));
		} else {
			uint64_t bits = 0;
			(void)T::take(s, 1, bits);
		}
	};
	static constexpr auto bell = [](const typename T::Name& s, int edge) {
		if constexpr (kEdge) {
			ck::kernel_add(edge);
		} else {
			T::raise(s, 1);
		}
	};
	Model m = model("s1.sticky-bell", {{K::signal, 2}});
	ring_regions<W>(m);
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		ring_reset<W>();
		news = T::make(K::signal);
		room = T::make(K::signal);
	};
	m.threads = {[] {
		             auto r = producer<W>();
		             for (uint64_t sent = 0; sent < kEntries;) {
			             if (r.space() == 0) {
				             if (r.prepare_wait(1) == ring::Wait::sleep) {
					             sleep(room, 1);
				             }
				             r.end_wait();
				             continue;
			             }
			             const uint64_t v = ++sent;
			             r.put(0, &v);
			             if (r.publish(1)) {
				             bell(news, 0);
			             }
		             }
	             },
	             [] {
		             auto r = consumer<W>();
		             while (g_received < kEntries) {
			             if (r.ready() == 0) {
				             if (r.prepare_wait(1) == ring::Wait::sleep) {
					             sleep(news, 0);
				             }
				             r.end_wait();
				             continue;
			             }
			             uint64_t v = 0;
			             r.get(0, &v);
			             ck::expect(v == ++g_received, "a stale slot");
			             if (r.release(1)) {
				             bell(room, 1);
			             }
		             }
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) {
		return unfinished(done);
	};
	return ck::check(m);
}

// A producer that sends one entry and is gone. `kSignalOnly`: the consumer does not watch its
// bell, which is what LLD-02.9 §4.6 warns of.
template <class W, bool kSignalOnly> Result peer_death()
{
	using T = Kit<W>;
	static typename T::Name s, w, b;
	Model m = model("ring.peer-death",
	                {{K::signal, 1}, {K::wait_set, 1}, {K::registration, 2}, {K::doorbell, 1}});
	ring_regions<W>(m);
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		ring_reset<W>();
		s = T::make(K::signal);
		w = T::make(K::wait_set);
		b = T::bell(s);
		(void)T::watch(w, s, 1, 1);
		(void)T::watch(w, b, KAOS_WS_PEER_GONE, 2);
	};
	m.threads = {[] {
		             auto r = producer<W>();
		             const uint64_t v = 1;
		             r.put(0, &v);
		             if (r.publish(1)) {
			             (void)T::ring(b);
		             }
		             T::drop_ringer(b);
	             },
	             [] {
		             auto r = consumer<W>();
		             for (bool gone = false; !gone;) {
			             if (r.ready() != 0) {
				             g_received++;
				             (void)r.release(1);
				             continue;
			             }
			             if (r.prepare_wait(1) == ring::Wait::sleep) {
				             uint64_t st = 0;
				             if (kSignalOnly) {
					             (void)T::take(s, 1, st);
				             } else {
					             const uint32_t n = T::gather(w, 0, st);
					             for (uint32_t i = 0; i < n; i++) {
						             gone = gone || g_events[1][i].cookie == 2;
					             }
				             }
			             }
			             r.end_wait();
		             }
		             g_received += r.ready(); // what it sent before its end
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		return g_received == 1 ? Why{} : Why{"an entry was lost"};
	};
	return ck::check(m);
}

// ---- Address waits
// ---------------------------------------------------------------------------------

template <class W> uint64_t addr_wait(uint32_t expected)
{
	using T = Kit<W>;
	return T::call(
	    [&]() -> uint64_t { return T::Addr::wait(thread(self() + 1), domain(1), 0, expected, 0); });
}
template <class W> uint32_t addr_wake(uint32_t from = 1)
{
	wait::Scan at{};
	do {
		(void)Kit<W>::Addr::wake(domain(from), 0, 0, at);
	} while (at.seq != 0);
	return at.woken;
}
Model addr_model(const char* name)
{
	Model m = model(name, {});
	m.regions.push_back(words(g_words, sizeof(g_words), "words"));
	return m;
}

template <class W> Result wait_vs_wake()
{
	static uint32_t woken;
	static uint64_t status;
	Model m = addr_model("aw.wait-vs-wake");
	m.reset = [] {
		Kit<W>::reset();
		woken = 0;
		status = ~0ull;
	};
	m.threads = {[] {
		             W::store32(g_words.data(), 1, Order::relaxed);
		             woken = addr_wake<W>(2); // no lock of the waiter's space orders the two
	             },
	             [] { status = addr_wait<W>(0); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		return status == (woken != 0 ? KAOS_OK : KAOS_WOULD_BLOCK) ? Why{} : Why{"a status"};
	};
	return ck::check(m);
}

// The word's memory is unmapped and destroyed, and the next in its slot is mapped there.
template <class W> Result wait_vs_unmap()
{
	static uint64_t status;
	Model m = addr_model("aw.wait-vs-unmap");
	m.reset = [] {
		Kit<W>::reset();
		status = ~0ull;
	};
	m.threads = {[] {
		             {
			             const obj::TicketGuard<W> g(g_space_locks.data(), obj::kRankSpace);
			             g_mapped_gen = 2;
			             g_frame_freed = true;
		             }
		             (void)addr_wake<W>();
	             },
	             [] {
		             status = addr_wait<W>(0);
		             ck::expect(status != KAOS_OK || g_translated[1] == 2,
					            "woken by a new memory's word");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (!done[0]) {
			return "the waker did not finish";
		}
		return wakes(c); // the waiter may sleep on, on either
	};
	return ck::check(m);
}

// Five waiters in one bucket, two of another word, two looked at in a step; one is killed.
template <class W> Result wake_all_steps()
{
	using T = Kit<W>;
	static constexpr std::array<uint64_t, 5> kVa = {8, 0, 8, 0, 0};
	static uint32_t woken;
	static bool killed;
	Model m = addr_model("aw.wake-all-steps");
	m.reset = [] {
		T::reset();
		woken = 0;
		killed = false;
		for (uint32_t i = 0; i < kVa.size(); i++) {
			(void)T::Addr::wait(thread(i + 3), domain(1), kVa[i], 0, 0);
		}
	};
	m.threads = {[] { woken = addr_wake<W>(); },
	             [] {
		             ThreadSlot& t =
		                 thread(5); // a waiter for the other word, which a step stops at
		             killed = T::S::queues[sched::kQueueAddress].unlink(t);
		             if (killed) {
			             T::S::wake(t);
		             }
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		for (uint32_t i = 0; i < kVa.size(); i++) {
			const std::int64_t want = kVa[i] == 0 || i == 2 ? 1 : 0;
			if (c[i + 2] != want) {
				return c[i + 2] < want ? "a waiter was left behind"
				                       : "a waiter was woken for nothing";
			}
		}
		return woken == 3 && killed && g_bucket.count == 1 ? Why{} : Why{"a wrong count"};
	};
	return ck::check(m);
}

// ---- Calls (LLD-02.2 §8.2)
// --------------------------------------------------------------------------

template <class W> Result readable_lost()
{
	using T = Kit<W>;
	static typename T::Name e, w;
	static uint64_t h;
	Model m =
	    model("ipc.readable-lost",
		      {{K::endpoint, 1}, {K::wait_set, 1}, {K::registration, 1}, {K::reply_token, 1}});
	m.reset = [] {
		T::reset();
		e = T::make(K::endpoint);
		ipc::endpoint_of(T::at(e)).limit = 4;
		w = T::make(K::wait_set);
		(void)T::watch(w, e, KAOS_WS_READABLE, 1);
		(void)T::k().install(T::table(), T::at(e), e.gen, KAOS_RIGHT_REPLY, false, h);
	};
	m.threads = {[] {
		             ck::expect(T::Ipc::kernel_call(0, thread(1), e.index, e.gen, 0,
					                                sched::KCall::Page, 5, nullptr, 0) == KAOS_OK,
					            "no call");
	             },
	             [] {
		             kaos::crucible::Frame& f = frame(2);
		             do {
			             uint64_t st = 0;
			             ck::expect(T::gather(w, 0, st) == 1, "a wait without an event");
			             f.x[kaos::crucible::rv64::reg(17)] = KAOS_SYS_IPC_RECV;
			             f.x[kaos::crucible::rv64::reg(10)] = h;
			             f.x[kaos::crucible::rv64::reg(11)] = 1; // a poll
			             T::Ipc::enter(1, thread(2), f);
		             } while (kaos::crucible::frame_result(f, 0) == KAOS_WOULD_BLOCK);
		             ck::expect(kaos::crucible::frame_result(f, 0) == KAOS_OK &&
					                kaos::crucible::frame_result(f, 1) == 5,
					            "a wrong call");
	             }};
	m.final = settled;
	return ck::check(m);
}

// ---- The cases
// --------------------------------------------------------------------------------------

using Sound = World<Flaws{}>;
template <wait::WaitFlaws F> using WaitFlaw = World<Flaws{.wait = F}>;
template <wait::BellFlaws F> using BellFlaw = World<Flaws{.bell = F}>;
template <wait::AddrFlaws F> using AddrFlaw = World<Flaws{.addr = F}>;
using F = wait::WaitFlaws;
using B = wait::BellFlaws;
using A = wait::AddrFlaws;
using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"sig.raise-vs-wait", E::pass, raise_vs_wait<Sound>, nullptr, true},
    {"sig.raise-vs-wait.flaw.bits-unlocked", E::flaw,
	 raise_vs_wait<WaitFlaw<F{.bits_unlocked = true}>>, "stranded"},
    {"sig.two-waiters", E::pass, two_waiters<Sound>, nullptr, true},
    {"sig.two-waiters.flaw.raise-to-all", E::flaw, two_waiters<WaitFlaw<F{.raise_to_all = true}>>,
	 "taken twice"},
    {"ws.post-vs-wait", E::pass, post_vs_wait<Sound>, nullptr, true},
    {"ws.post-vs-wait.flaw.wake-forgotten", E::flaw,
	 post_vs_wait<WaitFlaw<F{.wake_forgotten = true}>>, "stranded"},
    {"ws.watch-vs-raise", E::pass, watch_vs_raise<Sound>, nullptr, true},
    {"ws.watch-vs-raise.flaw.initial-unseen", E::flaw,
	 watch_vs_raise<WaitFlaw<F{.initial_unseen = true}>>, "stranded"},
    {"ws.watch-vs-raise.flaw.attach-drops", E::flaw,
	 watch_vs_raise<WaitFlaw<F{.attach_drops = true}>>, "stranded"},
    {"ws.unwatch-vs-post", E::pass, unwatch_vs_post<Sound>, nullptr, true},
    {"ws.unwatch-vs-post.flaw.post-unpinned", E::flaw,
	 unwatch_vs_post<WaitFlaw<F{.post_unpinned = true}>>, "another's registration"},
    {"ws.source-death", E::pass, source_death<Sound>, nullptr, true},
    {"ws.source-death.flaw.death-frees", E::flaw, source_death<WaitFlaw<F{.death_frees = true}>>,
	 "stranded"},
    {"ws.unwatch-vs-death", E::pass, unwatch_vs_death<Sound>, nullptr, true},
    {"ws.unwatch-vs-death.flaw.ends-unheld", E::flaw,
	 unwatch_vs_death<WaitFlaw<F{.ends_unheld = true}>>, "took another's registration"},
    {"ws.copy-fail-requeue", E::pass, copy_fail<Sound>, nullptr, true},
    {"ws.copy-fail-requeue.flaw.copy-fail-drops", E::flaw,
	 copy_fail<WaitFlaw<F{.copy_fail_drops = true}>>, "stranded"},
    {"db.peer-gone-vs-sleeper", E::pass, peer_gone<Sound, false>, nullptr, true},
    {"db.peer-gone-vs-sleeper.flaw.post-before-gone", E::flaw,
	 peer_gone<BellFlaw<B{.post_before_gone = true}>, false>, "stranded"},
    {"db.late-watch", E::pass, peer_gone<Sound, true>, nullptr, true},
    {"db.late-watch.flaw.gone-unkept", E::flaw, peer_gone<BellFlaw<B{.gone_unkept = true}>, true>,
	 "stranded"},
    {"db.ring-vs-signal-death", E::pass, ring_vs_death<Sound>, nullptr, true},
    {"db.ring-vs-signal-death.flaw.ring-any", E::flaw, ring_vs_death<BellFlaw<B{.ring_any = true}>>,
	 "rang another signal"},
    {"obj.doorbell-last-ringer", E::pass, last_ringer<Sound>, nullptr, true},
    {"obj.doorbell-last-ringer.flaw.manager-rings", E::flaw,
	 last_ringer<BellFlaw<B{.manager_rings = true}>>, "stranded"},
    {"s1.sticky-bell", E::pass, sticky_bell<Sound, false>, nullptr, true},
    {"s1.sticky-bell.flaw.edge", E::flaw, sticky_bell<Sound, true>, "stranded"},
    {"ring.peer-death", E::pass, peer_death<Sound, false>, nullptr, true},
    {"ring.peer-death.flaw.signal-only", E::flaw, peer_death<Sound, true>, "stranded"},
    {"aw.wait-vs-wake", E::pass, wait_vs_wake<Sound>, nullptr, true},
    {"aw.wait-vs-wake.flaw.compare-unlocked", E::flaw,
	 wait_vs_wake<AddrFlaw<A{.compare_unlocked = true}>>, "stranded"},
    {"aw.wait-vs-unmap", E::pass, wait_vs_unmap<Sound>, nullptr, true},
    {"aw.wait-vs-unmap.flaw.key-without-gen", E::flaw,
	 wait_vs_unmap<AddrFlaw<A{.key_without_gen = true}>>, "a new memory's word"},
    {"aw.wait-vs-unmap.flaw.space-unlocked", E::flaw,
	 wait_vs_unmap<World<Flaws{.space_unlocked = true}>>, "a freed frame"},
    {"aw.wake-all-steps", E::pass, wake_all_steps<Sound>, nullptr, true},
    {"aw.wake-all-steps.flaw.resume-blind", E::flaw,
	 wake_all_steps<AddrFlaw<A{.resume_blind = true}>>, "left behind"},
    {"ipc.readable-lost", E::pass, readable_lost<Sound>, nullptr, true},
    {"ipc.readable-lost.flaw.posted-early", E::flaw,
	 readable_lost<World<Flaws{.ipc = {.posted_early = true}}>>, "stranded"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("wait: an exception ended the run\n", stderr);
		return 2;
	}
}
