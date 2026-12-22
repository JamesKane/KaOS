// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The scheduler on Crucible-Host (LLD-02.5 §8), on the virtual clock except for `threaded`.
// Controls, each a build with one step wrong: the tree's recolouring, a preempted thread's place,
// the weight, the lag's bound, the budget's epoch, the idle mark, and the early wake.
#include "host_kernel.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <set>

using namespace kaos;
using namespace kaos::hosttest;
using core::object::DomainSlot;
using core::sched::Idx;
using core::sched::kNever;
using core::sched::SchedContextSlot;
using core::sched::SchedCore;
using core::sched::State;
using core::sched::ThreadSlot;
using core::sched::WaitKind;
using crucible::Frame;
using host::LambdaThread;
using host::MachineBuilder;
using host::user_call;
using host::UserAction;
using host::UserStep;
using obj::Status;
using Threads = HostKernel::Threads;
using Sched = HostKernel::Sched;

namespace {

constexpr uint32_t kAll =
    obj::kRightGrant | obj::kRightDestroy | obj::kRightInspect | obj::kRightManage;
constexpr uint64_t kMs = 1'000'000, kSec = 1'000 * kMs;
constexpr uint64_t kWait = 1000, kWake = 1001, kYield = 1002; // the test's calls
constexpr uint64_t kExitWord = 0x40000;

kaos_sched_config config(uint8_t kind, uint8_t priority, uint64_t budget = 0, uint64_t period = 0,
                         uint64_t quantum = 0)
{
	kaos_sched_config c{};
	c.kind = kind;
	c.priority = priority;
	c.budget_ns = budget;
	c.period_ns = period;
	c.quantum_ns = quantum;
	return c;
}
kaos_sched_config fixed(uint8_t priority)
{
	return config(KAOS_SCHED_FIXED, priority);
}
kaos_sched_config share(uint8_t priority)
{
	return config(KAOS_SCHED_TIMESHARE, priority);
}

struct Rig {
	HostKernel k;
	host::HostMachine& m;
	obj::CapTable root{};
	uint64_t domain_h = 0;
	DomainSlot* d = nullptr;
	uint64_t next_pc = 0x10000;
	uint64_t exit_frame = 0;
	std::vector<uint64_t> handles;

	// One wait queue, as an owner keeps it (§4.11).
	static inline uint32_t q_lock = 0;
	static inline std::vector<ThreadSlot*> q;
	static inline std::atomic<uint32_t> timed_out = 0;

	explicit Rig(host::HostMachine& machine, uint32_t cores = 1) : k(machine, cores), m(machine)
	{
		q.clear();
		q_lock = 0;
		timed_out = 0;
		m.on_core(0, [&] {
			(void)obj::table_init<HostKernel::World>(root);
			(void)Threads::domain_create(0, 0, kAll, root, k.koids[0], domain_h);
		});
		d = &core::object::domain_of(*pin(domain_h));
		m.on_core(0, [&] { exit_frame = k.map_page(*d, kExitWord, sv::ProtR | sv::ProtW); });
		k.use_scheduler();
		Sched::register_queue(core::sched::kQueueAddress,
		                      {.expire = expire,
		                       .unlink = unlink,
		                       .lock = [](uint64_t /*ref*/) -> uint32_t& { return q_lock; }});
		k.on_call = [this](uint32_t c, ThreadSlot& t, Frame& f) { call(c, t, f); };
	}
	~Rig() { q.clear(); }

	static bool take(ThreadSlot& t)
	{
		const auto at = std::find(q.begin(), q.end(), &t);
		if (at == q.end()) {
			return false;
		}
		q.erase(at);
		Sched::wait_leave(t);
		return true;
	}
	static void expire(ThreadSlot& t, uint64_t /*ref*/, uint64_t serial)
	{
		{
			const obj::TicketGuard<HostKernel::World> g(&q_lock, obj::kRankObject);
			if (core::sched::wait_record(t).wait_serial != serial || !take(t)) {
				return;
			}
			core::answer(Threads::saved(t).frame, KAOS_TIMED_OUT);
			timed_out++;
		}
		Sched::wake(t);
	}
	static bool unlink(ThreadSlot& t, uint64_t /*ref*/, core::sched::Ends /*ends*/)
	{
		const obj::TicketGuard<HostKernel::World> g(&q_lock, obj::kRankObject);
		return take(t);
	}
	void call(uint32_t c, ThreadSlot& t, Frame& f)
	{
		const uint64_t a0 = crucible::frame_arg(f, 0);
		switch (crucible::frame_call_number(f)) {
		case KAOS_SYS_THREAD_EXIT:
			Sched::exit_self(t, int64_t(a0));
			return;
		case kYield:
			core::answer(f, KAOS_OK);
			Sched::end_run(c, t, core::sched::EndWhy::Yield);
			return;
		case kWait: // a0: the deadline, or 0
			core::answer(f, KAOS_OK);
			{
				const obj::TicketGuard<HostKernel::World> g(&q_lock, obj::kRankObject);
				q.push_back(&t);
				Sched::wait_join(t, core::sched::queue_ref(core::sched::kQueueAddress, 7), 0,
				                 WaitKind::Restartable, a0 == 0 ? kNever : a0);
			}
			Sched::block(c, t);
			return;
		case kWake:
			core::answer(f, KAOS_OK, wake_one() ? 1 : 0);
			return;
		default:
			core::answer(f, KAOS_UNSUPPORTED);
		}
	}
	static bool wake_one()
	{
		ThreadSlot* t = nullptr;
		{
			const obj::TicketGuard<HostKernel::World> g(&q_lock, obj::kRankObject);
			if (q.empty()) {
				return false;
			}
			t = q.front();
			(void)take(*t);
		}
		Sched::wake(*t);
		return true;
	}

	obj::ObjectHeader* pin(uint64_t h)
	{
		obj::Kernel<HostKernel::World, core::object::Kinds<HostKernel::World>>::Pinned p;
		return k.kernel.lookup(root, h, 0, 0, p) == Status::ok ? p.obj : nullptr;
	}
	SchedContextSlot& context(const kaos_sched_config& c, uint32_t core = 0)
	{
		uint64_t h = 0;
		uint32_t s = 0;
		m.on_core(core, [&] {
			s = Sched::context_create(c, c.priority >= 192, 0, kAll, root, k.koids[core], h);
		});
		REQUIRE_OK(s);
		handles.push_back(h);
		return core::sched::context_of(*pin(h));
	}
	static void REQUIRE_OK(uint32_t s)
	{
		if (s != KAOS_OK) {
			throw std::runtime_error("setup: " + std::to_string(s));
		}
	}
	// A thread whose steps `next` gives; created, not started.
	ThreadSlot& thread(SchedContextSlot& x, std::function<UserStep(const Frame&)> next,
	                   uint64_t exit_word = 0)
	{
		uint64_t h = 0;
		Status s{};
		next_pc += 0x100;
		m.script_for_entry(next_pc, std::make_unique<LambdaThread>(std::move(next)));
		m.on_core(0, [&] {
			s = Threads::thread_create(
			    *d, x, {.pc = next_pc, .sp = 0x20000, .exit_word = exit_word}, kAll, root, h);
		});
		REQUIRE_OK(uint32_t(s));
		handles.push_back(h);
		return core::sched::thread_of(*pin(h));
	}
	ThreadSlot& spinner(SchedContextSlot& x)
	{
		return thread(x, [](const Frame&) { return UserStep{UserAction::compute, {}}; });
	}
	// The domain is to outlive the threads a test ends: with one that never starts.
	void keep_domain()
	{
		(void)thread(context(fixed(100)), [](const Frame&) { return UserStep{}; });
	}
	void pin_to(ThreadSlot& t, uint32_t core)
	{
		t.tflags |= core::sched::kPinned;
		t.core = uint16_t(core);
	}
	void start(ThreadSlot& t)
	{
		m.on_core(0, [&] { (void)Sched::start(t); });
		settle_core0();
	}
	// on_core is not a kernel entry: core 0's way out, for what was done on it from outside.
	void settle_core0()
	{
		m.on_core(0, [&] {
			if (k.current[0] == nullptr) {
				Sched::schedule(0);
			} else if (core(0).need_resched != 0) { // its user thread runs on: interrupt it
				m.send_ipi(1, host::Ipi::kick);
			}
		});
	}
	uint64_t now() const { return HostKernel::P::now_ns(); }
	bool run_for(uint64_t ns)
	{
		const uint64_t end = now() + ns;
		const host::RunResult got = m.run_until([&] { return now() >= end; }, ~uint64_t{0});
		return got == host::RunResult::done || got == host::RunResult::quiescent;
	}
	uint32_t exit_word() { return *reinterpret_cast<uint32_t*>(m.phys(exit_frame << 12, 4)); }
	SchedCore& core(uint32_t c) { return HostKernel::P::sched_core(c); }
};

// ---- The tree ----------------------------------------------------------------------------------

struct TreeNode {
	core::sched::RbLink link;
	uint32_t key;
};
std::vector<TreeNode> g_nodes;
struct TreeKey {
	static core::sched::RbLink& link(Idx i) { return g_nodes[i].link; }
	static bool less(Idx a, Idx b)
	{
		return g_nodes[a].key != g_nodes[b].key ? g_nodes[a].key < g_nodes[b].key : a < b;
	}
};
using TestTree = core::sched::RbTree<TreeKey>;

// The subtree's depth; every link and colour rule on the way. ~0: broken.
uint32_t depth(Idx n, Idx parent, uint32_t& black, std::vector<Idx>& order)
{
	if (n == 0) {
		black = 0;
		return 0;
	}
	uint32_t bl = 0, br = 0;
	const uint32_t l = depth(g_nodes[n].link.left, n, bl, order);
	order.push_back(n);
	const uint32_t r = depth(g_nodes[n].link.right, n, br, order);
	const bool red = TestTree::red(n);
	black = bl + (red ? 0 : 1);
	if (l == ~0u || r == ~0u || bl != br || TestTree::parent(n) != parent ||
	    (red && TestTree::red(parent))) {
		return ~0u;
	}
	return 1 + std::max(l, r);
}

} // namespace

KTEST_CASE(rbtree, reference)
{
	constexpr uint32_t kNodes = 2000;
	g_nodes.assign(kNodes + 1, {});
	std::mt19937_64 rng(kt_.seed + 1);
	std::set<std::pair<uint32_t, Idx>> want;
	std::vector<bool> in(kNodes + 1);
	Idx root = 0;
	// Ascending keys first: the worst case for a tree that does not balance.
	for (Idx i = 1; i <= kNodes; i++) {
		g_nodes[i].key = i;
		TestTree::insert(root, i);
		in[i] = true;
		want.insert({i, i});
	}
	for (uint32_t n = 0; n <= 1'000'000; n++) {
		if (n % 20'000 == 0) {
			std::vector<Idx> order;
			uint32_t black = 0;
			const uint32_t deep = depth(root, 0, black, order);
			const uint32_t most = 2 * (32 - uint32_t(__builtin_clz(uint32_t(order.size()) + 1)));
			REQUIRE(deep != ~0u);
			REQUIRE(deep <= most);
			REQUIRE(order.size() == want.size());
			REQUIRE(std::equal(order.begin(), order.end(), want.begin(),
			                   [](Idx a, const auto& b) { return a == b.second; }));
			REQUIRE(TestTree::max(root) == want.rbegin()->second);
		}
		const Idx i = Idx(1 + rng() % kNodes);
		if (in[i]) {
			TestTree::erase(root, i);
			want.erase({g_nodes[i].key, i});
		} else {
			g_nodes[i].key = uint32_t(rng() % 500); // many equal keys
			TestTree::insert(root, i);
			want.insert({g_nodes[i].key, i});
		}
		in[i] = !in[i];
		REQUIRE(TestTree::min(root) == (want.empty() ? 0 : want.begin()->second));
	}
}

KTEST_CASE(sched, weights)
{
	const auto& w = core::sched::kWeights.w;
	CHECK(w[37] == 1024);
	for (uint32_t p = 1; p + 8 <= core::sched::kTsPrioMax; p++) {
		CHECK(w[p + 8] + 1 >= 2 * w[p] && w[p + 8] <= 2 * w[p] + 1);
	}
}

// ---- Order and shares --------------------------------------------------------------------------

KAOS_HOST_TEST(sched, fixed_order, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	std::string ran;
	const auto worker = [&](char name, int steps) {
		return [&ran, name, n = steps](const Frame&) mutable {
			if (ran.empty() || ran.back() != name) {
				ran += name;
			}
			return n-- > 0 ? UserStep{UserAction::compute, {}} : user_call(KAOS_SYS_THREAD_EXIT);
		};
	};
	m.set_user_step(100'000);
	SchedContextSlot &low = r.context(fixed(100)), &high = r.context(fixed(150));
	ThreadSlot &a = r.thread(low, worker('a', 60)), &b = r.thread(low, worker('b', 60));
	ThreadSlot &h = r.thread(high, worker('H', 5)), &i = r.thread(high, worker('I', 5));
	r.start(a);
	r.start(b);
	CHECK(r.run_for(kMs));
	r.start(h);
	r.start(i);
	CHECK(m.run_until_quiescent() == host::RunResult::quiescent);
	// a is preempted 1 ms into its 4 ms turn, comes back first, and has only the rest of it.
	CHECK_MSG(ran == "aHIabab", ran.c_str());
	CHECK(a.cpu_time_ns >= 6 * kMs && b.cpu_time_ns >= 6 * kMs);
}

// A level's turn goes round however often a higher thread interrupts it.
KAOS_HOST_TEST(sched, preempted_turn, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	m.set_user_step(50'000);
	SchedContextSlot &low = r.context(fixed(100)), &high = r.context(fixed(150));
	ThreadSlot &a = r.spinner(low), &b = r.spinner(low);
	ThreadSlot& h = r.thread(high, [&, n = 0](const Frame&) mutable {
		return n++ % 2 == 0 ? UserStep{UserAction::compute, {}}
		                    : user_call(kWait, r.now() + kMs); // every ms, less than a quantum
	});
	r.start(a);
	r.start(b);
	r.start(h);
	CHECK(r.run_for(200 * kMs));
	const uint64_t ca = Sched::cpu_time(a), cb = Sched::cpu_time(b);
	CHECK(ca > 80 * kMs && cb > 80 * kMs);
}

KAOS_HOST_TEST(sched, ts_share, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	m.set_user_step(20'000);
	ThreadSlot &a = r.spinner(r.context(share(37))), &b = r.spinner(r.context(share(45)));
	r.start(a);
	r.start(b);
	CHECK(r.run_for(10 * kSec));
	const double ratio = double(Sched::cpu_time(b)) / double(Sched::cpu_time(a));
	CHECK_MSG(ratio > 1.96 && ratio < 2.04, "the shares are not 1 : 2");
}

KAOS_HOST_TEST(sched, sleeper_bound, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	m.set_user_step(20'000);
	SchedContextSlot& x = r.context(share(37));
	ThreadSlot& a = r.spinner(x);
	uint64_t woke = 0;
	ThreadSlot& s = r.thread(x, [&, n = 0](const Frame&) mutable {
		if (n++ == 0) {
			return user_call(kWait, r.now() + kSec);
		}
		woke = woke != 0 ? woke : r.now();
		return UserStep{UserAction::compute, {}};
	});
	r.start(a);
	r.start(s);
	CHECK(m.run_until([&] { return woke != 0; }, ~uint64_t{0}) == host::RunResult::done);
	const uint64_t a0 = Sched::cpu_time(a), s0 = Sched::cpu_time(s);
	CHECK(r.run_for(100 * kMs));
	const int64_t ahead = int64_t(Sched::cpu_time(s) - s0) - int64_t(Sched::cpu_time(a) - a0);
	// 2 ms of credit, and the rest is where in a 4 ms quantum the window ends.
	CHECK_MSG(ahead <= int64_t{10} * int64_t{kMs}, "the sleeper took more than its bonus");
	CHECK(ahead >= -int64_t(8 * kMs));
}

KAOS_HOST_TEST(sched, bands, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	m.set_user_step(20'000);
	ThreadSlot& idle = r.spinner(r.context(share(0)));
	r.start(idle);
	CHECK(r.run_for(20 * kMs));
	CHECK(Sched::cpu_time(idle) > 0);
	ThreadSlot& t = r.spinner(r.context(share(10)));
	r.start(t); // and preempts the idle band at once
	CHECK(r.k.current[0] == &idle && r.core(0).need_resched == 1);
	CHECK(r.run_for(50 * kMs));
	const uint64_t i0 = Sched::cpu_time(idle);
	CHECK(r.run_for(50 * kMs));
	CHECK(Sched::cpu_time(idle) == i0);
	// CONFIGURE counts from the next enqueue; the 10 becomes idle-band work itself.
	m.on_core(0, [&] {
		CHECK(Sched::configure(Threads::context_at(t.sched), share(0), false) == KAOS_OK);
	});
	CHECK(r.run_for(100 * kMs));
	CHECK(Sched::cpu_time(idle) > i0 + 40 * kMs);
	// BIND to a Fixed context: nothing else runs.
	SchedContextSlot& f = r.context(fixed(90));
	m.on_core(0, [&] { CHECK(Sched::bind(t, f) == Status::ok); });
	CHECK(r.run_for(20 * kMs));
	const uint64_t i1 = Sched::cpu_time(idle);
	CHECK(r.run_for(50 * kMs));
	CHECK(Sched::cpu_time(idle) == i1);
	CHECK(f.bound_threads == 1);
}

// ---- Budgets -----------------------------------------------------------------------------------

KAOS_HOST_TEST(sched, budget, MachineBuilder::qemu_virt().cores(3))
{
	Rig r(m, 3);
	m.set_user_step(10'000);
	SchedContextSlot& x = r.context(config(KAOS_SCHED_FIXED, 100, 10 * kMs, 100 * kMs));
	ThreadSlot* t[3] = {&r.spinner(x), &r.spinner(x), &r.spinner(x)};
	for (ThreadSlot* s : t) {
		r.start(*s);
	}
	uint64_t last[3] = {}, before = 0;
	uint32_t starved = 0, over = 0;
	for (uint32_t period = 0; period < 100; period++) {
		CHECK(m.run_until([&, at = x.next_refill] { return x.next_refill != at; }, ~uint64_t{0}) ==
		      host::RunResult::done);
		uint64_t sum = 0;
		for (uint32_t i = 0; i < 3; i++) {
			sum += Sched::cpu_time(*t[i]);
			starved += period > 1 && Sched::cpu_time(*t[i]) == last[i];
			last[i] = Sched::cpu_time(*t[i]);
		}
		over += sum - before > 10 * kMs + 100'000; // the slices' ends are seen a step late
		before = sum;
	}
	CHECK(over == 0);
	CHECK(starved == 0);
	CHECK(before > 950 * kMs);
}

// Ten slices of 1 ms a period, each seen to end up to 0.7 ms late: only the last one's lateness is
// not paid for.
KAOS_HOST_TEST(sched, budget_overrun, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m, 1);
	m.set_user_step(850'000);
	ThreadSlot& t = r.spinner(r.context(config(KAOS_SCHED_FIXED, 100, 10 * kMs, 100 * kMs, kMs)));
	r.start(t);
	CHECK(r.run_for(10'000 * kMs));
	const uint64_t ran = Sched::cpu_time(t);
	CHECK(ran >= 1000 * kMs);
	CHECK_MSG(ran <= 1100 * kMs, "the slices' late ends were free");
}

// §4.3: a slice that spans a refill gives nothing to the new period.
KTEST_CASE(sched, budget_epoch)
{
	using W = sync::NativeWorld;
	uint64_t word = 10 * kMs;
	const uint64_t s = core::sched::budget_take<W>(&word, 4 * kMs);
	CHECK((s & core::sched::kBudgetLeft) == 4 * kMs && word == 6 * kMs);
	core::sched::budget_give_back<W>(&word, s >> 48, kMs);
	CHECK(word == 7 * kMs);
	core::sched::budget_refill<W>(&word, 10 * kMs);
	core::sched::budget_give_back<W>(&word, s >> 48, kMs);
	CHECK_MSG((word & core::sched::kBudgetLeft) == 10 * kMs,
	          "a slice of the old period added to the new budget");
	CHECK(word >> 48 == 1);
	CHECK((core::sched::budget_take<W>(&word, 20 * kMs) & core::sched::kBudgetLeft) == 10 * kMs);
	CHECK((core::sched::budget_take<W>(&word, 1) & core::sched::kBudgetLeft) == 0);
}

KAOS_HOST_TEST(sched, refill_batch, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	m.set_user_step(10'000);
	SchedContextSlot& x = r.context(config(KAOS_SCHED_FIXED, 100, kMs, 100 * kMs, 100'000));
	std::vector<ThreadSlot*> t;
	for (int i = 0; i < 100; i++) {
		t.push_back(&r.spinner(x));
		r.start(*t.back());
	}
	CHECK(r.run_for(50 * kMs));
	CHECK(x.throttled_count == 100);
	std::map<uint32_t, uint32_t> drops; // the largest fall of the list at one timer event
	uint32_t was = 100, worst = 0, events = 0;
	const auto on_timer = r.k.on_timer;
	r.k.on_timer = [&](uint32_t c) {
		const uint32_t b = x.throttled_count;
		on_timer(c);
		worst = std::max(worst, b - x.throttled_count);
		events++;
	};
	(void)was;
	const uint64_t epoch = x.budget >> 48;
	CHECK(r.run_for(100 * kMs));
	CHECK(worst == 16);
	CHECK(x.budget >> 48 == epoch + 1); // the batches after the first refill nothing
	CHECK(events < 40);                 // and no storm of timers while the budget is spent
	for (int i = 0; i < 10; i++) {
		CHECK(r.run_for(100 * kMs));
	}
	uint32_t starved = 0;
	uint64_t sum = 0;
	for (ThreadSlot* s : t) {
		starved += Sched::cpu_time(*s) == 0;
		sum += Sched::cpu_time(*s);
	}
	CHECK_MSG(starved == 0, "a throttled thread never had its turn");
	CHECK(sum <= 13 * kMs);
	// Without a budget from the next refill on, all of them run.
	m.on_core(0, [&] { CHECK(Sched::configure(x, fixed(100), false) == KAOS_OK); });
	CHECK(r.run_for(250 * kMs));
	CHECK(x.throttled_count == 0 && x.refill_kind == 0);
	// And with one again, its first period starts now.
	m.on_core(0, [&] {
		CHECK(Sched::configure(x, config(KAOS_SCHED_FIXED, 100, kMs, 50 * kMs), false) == KAOS_OK);
	});
	CHECK(x.refill_kind != 0);
	CHECK(r.run_for(20 * kMs));
	CHECK(x.throttled_count == 100);
}

// ---- Waits and ends ----------------------------------------------------------------------------

KAOS_HOST_TEST(sched, wait_timeout, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	uint64_t want = 0, got = 0, status = ~uint64_t{0};
	ThreadSlot& t = r.thread(r.context(share(37)), [&, n = 0](const Frame& f) mutable {
		if (n++ == 0) {
			want = r.now() + 5 * kMs;
			return user_call(kWait, want);
		}
		if (got == 0) {
			got = r.now();
			status = f.x[crucible::rv64::reg(10)];
		}
		return user_call(KAOS_SYS_THREAD_EXIT);
	});
	r.start(t);
	CHECK(m.run_until_quiescent() == host::RunResult::quiescent);
	CHECK(status == KAOS_TIMED_OUT);
	CHECK(got >= want && got < want + 10'000);
	CHECK(r.timed_out == 1u);
	CHECK(r.core(0).timer_count == 0 && Threads::state(t) == State::Exited);
}

// A deadline's node stays when the wait ends early, and does nothing when it fires.
KAOS_HOST_TEST(sched, stale_deadline, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	std::vector<uint64_t> status;
	ThreadSlot& t = r.thread(r.context(share(37)), [&, n = 0](const Frame& f) mutable {
		if (n > 0 && n <= 2) {
			status.push_back(f.x[crucible::rv64::reg(10)]);
		}
		switch (n++) {
		case 0:
			return user_call(kWait, r.now() + 5 * kMs);
		case 1:
			return user_call(kWait);
		default:
			return user_call(KAOS_SYS_THREAD_EXIT);
		}
	});
	r.start(t);
	CHECK(m.run_until([&] { return Threads::state(t) == State::Blocked; }) ==
	      host::RunResult::done);
	const auto wake = [&] {
		m.on_core(0, [&] { CHECK(Rig::wake_one()); });
		r.settle_core0();
	};
	wake();
	CHECK(r.run_for(10 * kMs)); // the old deadline passes during the second wait
	CHECK(r.timed_out == 0u && Threads::state(t) == State::Blocked);
	CHECK(r.core(0).timer_count == 0);
	wake();
	CHECK(m.run_until_quiescent() == host::RunResult::quiescent);
	CHECK(status == (std::vector<uint64_t>{KAOS_OK, KAOS_OK}));
	CHECK(Threads::state(t) == State::Exited);
}

KAOS_HOST_TEST(sched, kill_states, MachineBuilder::qemu_virt().cores(2))
{
	Rig r(m, 2);
	r.keep_domain();
	SchedContextSlot& x = r.context(fixed(100));
	const auto killed = [&](ThreadSlot& t, State from) {
		*reinterpret_cast<uint32_t*>(m.phys(r.exit_frame << 12, 4)) = 0;
		CHECK_MSG(Threads::state(t) == from, "the thread is not in the state under test");
		m.on_core(0, [&] {
			Sched::kill(t, 42);
			Sched::kill(t, 43); // the first code stands
		});
		r.settle_core0();
		CHECK(m.run_until([&] { return Threads::state(t) == State::Exited; }, 100'000) ==
		      host::RunResult::done);
		CHECK(t.exit_code == 42);
		CHECK_MSG(r.exit_word() == 1, "the exit word was not written");
	};
	const auto spin = [](const Frame&) { return UserStep{UserAction::compute, {}}; };

	killed(r.thread(x, spin, kExitWord), State::Created);

	ThreadSlot& running = r.thread(x, spin, kExitWord);
	r.pin_to(running, 1);
	r.start(running);
	CHECK(r.run_for(100'000));
	ThreadSlot& ready = r.thread(x, spin, kExitWord);
	r.pin_to(ready, 1);
	r.start(ready);
	killed(ready, State::Ready);
	killed(running, State::Running);

	ThreadSlot& blocked = r.thread(x, [](const Frame&) { return user_call(kWait); }, kExitWord);
	r.start(blocked);
	CHECK(r.run_for(100'000));
	killed(blocked, State::Blocked);
	CHECK(Rig::q.empty());

	SchedContextSlot& b = r.context(config(KAOS_SCHED_FIXED, 100, kMs, 1000 * kMs));
	ThreadSlot& throttled = r.thread(b, spin, kExitWord);
	r.start(throttled);
	CHECK(r.run_for(5 * kMs));
	killed(throttled, State::Throttled);
	CHECK(b.throttled_count == 0 && b.throttled_head == 0 && b.throttled_tail == 0);
	CHECK(r.d->live_threads == 1u); // the keeper
}

// Everything a run took comes back, a context's refill timer included.
KAOS_HOST_TEST(sched, no_leaks, MachineBuilder::qemu_virt().cores(2))
{
	Rig r(m, 2);
	SchedContextSlot& x = r.context(config(KAOS_SCHED_FIXED, 100, 5 * kMs, 10 * kMs));
	SchedContextSlot& y = r.context(share(20));
	for (int i = 0; i < 6; i++) {
		ThreadSlot& t = r.thread(i % 2 != 0 ? x : y, [&, n = 0](const Frame&) mutable {
			return n++ < 20 ? user_call(n % 3 == 0 ? kWait : kYield, r.now() + kMs)
			                : user_call(KAOS_SYS_THREAD_EXIT);
		});
		r.start(t);
		if (i == 3) {
			m.on_core(0, [&] { CHECK(Sched::bind(t, y) == Status::ok); });
		}
	}
	CHECK(m.run_until([&] { return r.d->live_threads == 0; }) == host::RunResult::done);
	m.on_core(0, [&] {
		for (const uint64_t h : r.handles) {
			CHECK(r.k.kernel.cap_close(r.root, h, false) == Status::ok);
		}
		r.k.reclaim_all();
	});
	CHECK(r.k.slots_out(obj::Kind::thread) == 0u);
	CHECK(r.k.slots_out(obj::Kind::sched_context) == 0u);
	CHECK(r.core(0).timer_count + r.core(1).timer_count == 0);
	CHECK(m.run_until_quiescent() == host::RunResult::quiescent);
}

// ---- The reclaim thread (LLD-02.3 §4.7) --------------------------------------------------------

void reclaim_threads(host::HostMachine& m, Rig& r, ktest::Context& kt_)
{
	m.on_core(0, [&] {
		for (uint32_t c = 0; c < 2; c++) {
			CHECK(Sched::reclaim_thread_create(c, r.k.koids[0]) == Status::ok);
		}
	});
	r.settle_core0();
}

// 50 ms of teardown in 0.1 ms steps, on a core with a thread of priority `beside` that would spin
// for ever: the reclaim thread does it all, and takes no more than its 5 % for it.
void reclaim_beside(host::HostMachine& m, ktest::Context& kt_, uint8_t beside)
{
	Rig r(m, 2);
	using K = core::object::Kinds<HostKernel::World>;
	constexpr uint8_t kMemory = uint8_t(obj::Kind::memory);
	static uint32_t steps;
	static host::HostMachine* machine;
	steps = 0;
	machine = &m;
	K::ops[kMemory] = {.teardown_small = [](obj::ObjectHeader&) { return false; },
	                   .teardown_step =
	                       [](obj::ObjectHeader&) {
		                       machine->clock().advance(100'000);
		                       return ++steps == 500;
	                       }};
	const uint32_t threads = r.k.slots_out(obj::Kind::thread);
	reclaim_threads(m, r, kt_);
	CHECK(r.k.slots_out(obj::Kind::thread) == threads + 2);
	ThreadSlot& spin = r.spinner(r.context(fixed(beside)));
	r.pin_to(spin, 1);
	r.start(spin);
	CHECK(r.run_for(20 * kMs));
	ThreadSlot& reclaimer = Threads::thread_at(r.core(1).reclaim_thread);
	CHECK(Threads::state(reclaimer) == State::Blocked);

	uint64_t h = 0;
	m.on_core(1, [&] {
		CHECK(r.k.kernel.create(
		          kMemory, 0, [](obj::ObjectHeader&) {}, kAll, r.root, r.k.koids[1], h) ==
		      Status::ok);
		CHECK(r.k.kernel.cap_close(r.root, h, false) == Status::ok);
	});
	const uint64_t t0 = r.now(), before = Sched::cpu_time(spin);
	CHECK(m.run_until(
	          [&] { return r.k.slots_out(obj::Kind::memory) == 0 || r.now() > t0 + 2000 * kMs; },
	          ~uint64_t{0}) == host::RunResult::done);
	CHECK_MSG(steps != 0, "the reclaim thread never ran");
	const uint64_t took = r.now() - t0, ran = Sched::cpu_time(spin) - before;
	CHECK(steps == 500);
	CHECK(took >= 900 * kMs && took <= 1100 * kMs);
	CHECK(ran >= took * 93 / 100);
	CHECK(r.run_for(20 * kMs));
	CHECK(Threads::state(reclaimer) == State::Blocked);
}
KAOS_HOST_TEST(sched, reclaim, MachineBuilder::qemu_virt().cores(2))
{
	reclaim_beside(m, kt_, 100);
}
// The same share, though the other would never let it run.
KAOS_HOST_TEST(sched, reclaim_guaranteed, MachineBuilder::qemu_virt().cores(2))
{
	reclaim_beside(m, kt_, 255);
}

// A domain with 200 pages in as many tables ends: a reclaim thread gives everything back.
KAOS_HOST_TEST(sched, reclaim_domain, MachineBuilder::qemu_virt().cores(2))
{
	Rig r(m, 2);
	reclaim_threads(m, r, kt_);
	const uint64_t frames = r.k.frames_out;
	const uint32_t domains = r.k.slots_out(obj::Kind::domain);
	m.on_core(0, [&] {
		uint64_t h = 0;
		CHECK(Threads::domain_create(0, 0, kAll, r.root, r.k.koids[0], h) == Status::ok);
		DomainSlot& child = core::object::domain_of(*r.pin(h));
		for (uint32_t i = 0; i < 200; i++) {
			CHECK(r.k.map_page(child, 0x10000 + i * uint64_t{0x201000}, sv::ProtR) != 0);
		}
		CHECK(r.k.kernel.cap_close(r.root, h, false) == Status::ok);
	});
	CHECK(r.k.slots_out(obj::Kind::domain) == domains + 1);
	r.settle_core0();
	CHECK(r.run_for(50 * kMs));
	CHECK(r.k.slots_out(obj::Kind::domain) == domains);
	CHECK(r.k.frames_out == frames);
}

// ---- Placement ---------------------------------------------------------------------------------

KAOS_HOST_TEST(sched, placement, MachineBuilder::qemu_virt().cores(4))
{
	Rig r(m, 4);
	SchedContextSlot& x = r.context(fixed(100));
	std::vector<ThreadSlot*> t;
	for (int i = 0; i < 8; i++) {
		t.push_back(&r.spinner(x));
		r.start(*t.back());
		CHECK(r.run_for(20'000));
	}
	uint32_t on[4] = {};
	for (ThreadSlot* s : t) {
		on[s->core]++;
	}
	CHECK(on[0] == 2 && on[1] == 2 && on[2] == 2 && on[3] == 2);
	// A higher thread is placed somewhere and runs there at once.
	ThreadSlot& h = r.spinner(r.context(fixed(150)));
	const uint64_t t0 = r.now();
	r.start(h);
	CHECK(m.run_until([&] { return r.k.current[h.core] == &h; }) == host::RunResult::done);
	CHECK(r.now() - t0 < 100'000);
	// The load words say every core is busy, and an even count means nobody is writing.
	CHECK(r.run_for(kMs));
	for (uint32_t c = 0; c < 4; c++) {
		CHECK(r.k.loads[c].running == 1 && r.k.loads[c].seq % 2 == 0);
	}
}

// ---- Parallel ----------------------------------------------------------------------------------

// Threads that wait and wake each other across four cores: no wake is lost, and none runs before
// its last core has saved it. Lost, a core sleeps for good with work queued and the run ends at
// its limit.
KAOS_HOST_TEST(threaded, lost_wakeup,
               MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	Rig r(m, 4);
	r.k.slow_save = true;
	constexpr uint32_t kThreads = 6, kRounds = 20'000;
	SchedContextSlot& x = r.context(fixed(100));
	std::atomic<uint32_t> left = kThreads, tokens = 0;
	std::atomic<uint64_t> sleeps = 0;
	// Half make tokens, half take them; a taker sleeps when there is none.
	r.k.on_call = [&](uint32_t c, ThreadSlot& t, Frame& f) {
		const uint64_t call = crucible::frame_call_number(f);
		if (call == kWake) {
			tokens++;
			(void)Rig::wake_one();
			core::answer(f, KAOS_OK);
		} else if (call == kWait) {
			core::answer(f, KAOS_OK, 0);
			{
				const obj::TicketGuard<HostKernel::World> g(&Rig::q_lock, obj::kRankObject);
				uint32_t have = tokens.load();
				while (have != 0 && !tokens.compare_exchange_weak(have, have - 1)) {
				}
				if (have != 0) {
					core::answer(f, KAOS_OK, 1);
					return;
				}
				Rig::q.push_back(&t);
				Sched::wait_join(t, core::sched::queue_ref(core::sched::kQueueAddress, 7), 0,
				                 WaitKind::Restartable);
			}
			sleeps++;
			Sched::block(c, t);
		} else {
			left--;
			r.call(c, t, f);
		}
	};
	for (uint32_t i = 0; i < kThreads; i++) {
		const bool makes = i % 2 != 0;
		ThreadSlot& t = r.thread(x, [makes, n = 0u](const Frame& f) mutable {
			n += makes || (n != 0 && f.x[crucible::rv64::reg(11)] == 1) ? 1 : 0;
			n += n == 0;
			return n <= kRounds ? user_call(makes ? kWake : kWait)
			                    : user_call(KAOS_SYS_THREAD_EXIT);
		});
		m.on_core(0, [&] { (void)Sched::start(t); });
	}
	r.settle_core0();
	const bool done = r.k.run_threaded([&] { return left == 0; }, 3'000'000);
	if (!done) {
		std::fprintf(stderr, "left %u tokens %u sleeps %llu asleep %zu\n", left.load(),
		             tokens.load(), (unsigned long long)sleeps.load(), Rig::q.size());
		for (uint32_t c = 0; c < 4; c++) {
			std::fprintf(stderr, "core %u queued %u idle %u kick %llu current %p\n", c,
			             r.core(c).nr_queued, r.core(c).cflags,
			             (unsigned long long)r.core(c).kick_pending, (void*)r.k.current[c]);
		}
	}
	CHECK_MSG(done, "a core sleeps with a thread to run");
	CHECK(sleeps > 0u);
	CHECK_MSG(r.k.resumed_unsaved == 0u, "a thread ran before its last core had saved it");
}

// Two threads hand one token back and forth: a wake lost once stops both for good. Pinned to two
// cores, each wake finds the other core on its way to idle; free, it finds the thread on its way
// off the core, and may take it to another.
void ping_pong(host::HostMachine& m, ktest::Context& kt_, bool pinned)
{
	Rig r(m, 4);
	r.k.slow_save = !pinned;
	constexpr uint64_t kRounds = 20'000;
	SchedContextSlot& x = r.context(fixed(100));
	std::array<ThreadSlot*, 2> t{};
	bool token[2] = {true, false}; // under q_lock
	std::atomic<uint32_t> left = 2;
	r.k.on_call = [&](uint32_t c, ThreadSlot& self, Frame& f) {
		// a0: 1 to pass the token on first; then wait for it. An exit passes it on for good.
		const bool exits = crucible::frame_call_number(f) == KAOS_SYS_THREAD_EXIT;
		const bool pass = exits || crucible::frame_arg(f, 0) != 0;
		const uint32_t me = &self == t[0] ? 0 : 1;
		core::answer(f, KAOS_OK);
		if (pass) {
			bool woke = false;
			{
				const obj::TicketGuard<HostKernel::World> g(&Rig::q_lock, obj::kRankObject);
				token[me] = false;
				token[1 - me] = true;
				woke = left == 2 && Rig::take(*t[1 - me]);
			}
			if (woke) {
				Sched::wake(*t[1 - me]);
			}
		}
		if (exits) {
			left--;
			Sched::exit_self(self, 0);
			return;
		}
		{
			const obj::TicketGuard<HostKernel::World> g(&Rig::q_lock, obj::kRankObject);
			if (token[me]) {
				return;
			}
			Rig::q.push_back(&self);
			Sched::wait_join(self, core::sched::queue_ref(core::sched::kQueueAddress, 7), 0,
			                 WaitKind::Restartable);
		}
		Sched::block(c, self);
	};
	for (uint32_t i = 0; i < 2; i++) {
		t[i] = &r.thread(x, [n = uint64_t{0}](const Frame&) mutable {
			n++;
			return n > kRounds ? user_call(KAOS_SYS_THREAD_EXIT) : user_call(kWait, n > 1);
		});
		if (pinned) {
			r.pin_to(*t[i], i);
		}
	}
	m.on_core(0, [&] {
		(void)Sched::start(*t[0]);
		(void)Sched::start(*t[1]);
	});
	r.settle_core0();
	CHECK_MSG(r.k.run_threaded([&] { return left == 0; }, 10'000'000),
	          "a core sleeps with a thread to run");
	CHECK_MSG(r.k.resumed_unsaved == 0u, "a thread ran before its last core had saved it");
}

KAOS_HOST_TEST(threaded, ping_pong_pinned,
               MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	ping_pong(m, kt_, true);
}
KAOS_HOST_TEST(threaded, ping_pong_free,
               MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	ping_pong(m, kt_, false);
}

// Kills that race waits, wakes and exits.
KAOS_HOST_TEST(threaded, kill_race, MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	Rig r(m, 4);
	r.k.slow_save = true;
	constexpr uint32_t kVictims = 200;
	SchedContextSlot& x = r.context(fixed(100));
	SchedContextSlot& b = r.context(config(KAOS_SCHED_FIXED, 100, kMs, 3 * kMs, 100'000));
	std::vector<ThreadSlot*> victims;
	victims.reserve(kVictims);
	for (uint32_t i = 0; i < kVictims; i++) {
		victims.push_back(&r.thread(i % 3 == 0 ? b : x, [&, n = i](const Frame&) mutable {
			switch (n++ % 4) {
			case 0:
				return user_call(kWait, HostKernel::P::now_ns() + 50'000);
			case 1:
				return user_call(kWake);
			case 2:
				return user_call(kYield);
			default:
				return UserStep{UserAction::compute, {}};
			}
		}));
	}
	std::atomic<uint32_t> next = 0, over = 0;
	std::atomic<bool> empty = false;
	r.k.on_domain_empty = [&](DomainSlot&) { empty = next >= kVictims + 8; };
	constexpr uint64_t kKill = 1003;
	r.k.on_call = [&](uint32_t c, ThreadSlot& t, Frame& f) {
		if (crucible::frame_call_number(f) != kKill) {
			r.call(c, t, f);
			return;
		}
		core::answer(f, KAOS_OK);
		if (const uint32_t i = next++; i < kVictims) {
			(void)Sched::start(*victims[i]);
			if (i >= 8) {
				Sched::kill(*victims[i - 8], int64_t(i));
			}
		} else if (i < kVictims + 8) {
			Sched::kill(*victims[i - 8], int64_t(i));
		} else {
			over++;
			Sched::exit_self(t, 0);
		}
	};
	SchedContextSlot& top = r.context(fixed(150));
	for (int i = 0; i < 2; i++) {
		ThreadSlot& killer = r.thread(top, [n = 0](const Frame&) mutable {
			return n++ % 8 != 0 ? UserStep{UserAction::compute, {}} : user_call(kKill);
		});
		m.on_core(0, [&] { (void)Sched::start(killer); });
	}
	r.settle_core0();
	CHECK(r.k.run_threaded([&] { return over == 2 && empty; }, 3'000'000));
	CHECK(r.k.resumed_unsaved == 0u);
	CHECK(Rig::q.empty());
}
