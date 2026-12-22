// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Memory objects, mappings and faults on Crucible-Host (M6.objects: LLD-02.4 §4.7, §4.15, §4.17,
// §6, §8.1). `recount` walks every index and page table and holds each frame's units, and each
// domain's frames, to what it finds. Controls: a mapping's frames freed before the shootdown, and
// a count that is refused at its limit but not undone.
#include "calls_rig.hpp"

#include <map>
#include <random>
#include <set>

using namespace kaos;
using namespace kaos::hosttest;
using core::vm::Fault;
using core::vm::MemorySlot;
using crucible::Access;
using host::UserAction;
using Vm = HostKernel::Vm;
using F = HostKernel::FrameWorld;
using Pinned = obj::Kernel<HostKernel::World, core::object::Kinds<HostKernel::World>>::Pinned;

namespace {

constexpr uint64_t kPage = 4096, kBase = crucible::layout::USER_BASE;
constexpr uint8_t R = KAOS_PROT_READ, RW = KAOS_PROT_READ | KAOS_PROT_WRITE, X = KAOS_PROT_EXEC,
                  RX = KAOS_PROT_READ | KAOS_PROT_EXEC;

UserStep load(uint64_t va)
{
	return {UserAction::load, {va, 8}};
}
UserStep store(uint64_t va, uint64_t v)
{
	return {UserAction::store, {va, v, 8}};
}

// Every frame below an index's node: pages into `pages`, all of them counted.
uint64_t walk_index(mem::Pfn n, uint8_t level, std::map<mem::Pfn, uint32_t>& pages)
{
	if (n == mem::kNoPfn) {
		return 0;
	}
	uint64_t all = 1;
	for (uint32_t i = 0; i < mem::kFanout; i++) {
		const auto e = mem::Pfn(F::node_load(n, i));
		if (e != mem::kNoPfn) {
			if (level == 1) {
				pages[e]++;
				all++;
			} else {
				all += walk_index(e, uint8_t(level - 1), pages);
			}
		}
	}
	return all;
}

// The kernel by its own functions: domains, objects of domain 0's or theirs, and the recount.
struct Bench {
	HostKernel k;
	host::HostMachine& m;
	obj::CapTable root{};
	std::vector<uint64_t> domains;

	explicit Bench(host::HostMachine& machine, uint32_t n) : k(machine, 1), m(machine)
	{
		(void)obj::table_init<HostKernel::World>(root);
		for (uint32_t i = 0; i < n; i++) {
			uint64_t h = 0;
			(void)Threads::domain_create(0, 0, KAOS_RIGHTS_COMMON, root, k.koids[0], h);
			domains.push_back(h);
		}
	}
	obj::ObjectHeader& named(uint64_t h)
	{
		return *pinned(h).obj; // the handle keeps it
	}
	Pinned pinned(uint64_t h)
	{
		Pinned p;
		(void)k.kernel.lookup(root, h, 0, 0, p);
		return p;
	}
	DomainSlot& domain(uint32_t i) { return core::object::domain_of(named(domains[i])); }
	uint32_t index(uint32_t i) { return Threads::index_of(domain(i).header); }

	uint32_t create(uint32_t owner, uint64_t pages, uint64_t flags, uint64_t max, uint64_t& h)
	{
		core::vm::ObjRef r{};
		if (const Status s = Vm::create(owner, pages, flags, max, k.koids[0], r); s != Status::ok) {
			return uint32_t(s);
		}
		while (!Vm::filled(Vm::at(r))) {
			if (!Vm::fill_step(Vm::at(r))) {
				Vm::abandon(r);
				return KAOS_NO_MEMORY;
			}
		}
		const Status s =
		    k.kernel.install(root, Vm::at(r).header, r.gen, Vm::rights_of(flags), false, h);
		if (s != Status::ok) {
			Vm::abandon(r);
		}
		return uint32_t(s);
	}
	uint32_t map(uint32_t d, uint64_t h, uint64_t first, uint64_t pages, uint64_t at, bool fixed,
	             uint8_t prot, uint64_t& va)
	{
		Pinned p = pinned(h);
		return Vm::map(domain(d), p, first, pages, at, fixed, prot, va);
	}
	uint32_t unmap(uint32_t d, uint64_t va, uint64_t pages)
	{
		uint32_t s;
		for (bool again = false; (s = Vm::unmap(domain(d), va, pages, again)) == core::vm::kAgain;
		     again = true) {
		}
		return s;
	}
	uint32_t protect(uint32_t d, uint64_t va, uint64_t pages, uint8_t prot)
	{
		uint32_t s;
		uint64_t at = 0;
		while ((s = Vm::protect(domain(d), va, pages, prot, at)) == core::vm::kAgain) {
		}
		return s;
	}
	void close(uint64_t h, bool destroy) { (void)k.kernel.cap_close(root, h, destroy); }

	// `mapped`: every page that may be mapped, by domain. `objects`: handles that are open.
	bool recount(const std::vector<std::set<uint64_t>>& mapped,
	             const std::vector<uint64_t>& objects, std::string& why)
	{
		std::map<mem::Pfn, uint32_t> maps, holds;
		std::map<uint32_t, uint64_t> owned;
		for (const uint64_t h : objects) {
			Pinned p = pinned(h);
			if (p.obj == nullptr) {
				continue;
			}
			MemorySlot& o = core::vm::memory_of(*p.obj);
			const uint64_t before = holds.size();
			owned[o.header.owner] += walk_index(o.root, o.height, holds);
			if (holds.size() - before != o.resident) {
				why = "resident";
				return false;
			}
		}
		for (uint32_t i = 0; i < domains.size(); i++) {
			DomainSlot& d = domain(i);
			uint64_t leaves = 0;
			for (const uint64_t va : mapped[i]) {
				if (const auto t = sv::translate(d.space, k.phys, va); t.ok) {
					maps[mem::pfn_of(t.pa)]++;
					leaves++;
				}
			}
			uint64_t table = 0;
			if (d.map_dir != mem::kNoPfn) {
				std::map<mem::Pfn, uint32_t> records;
				table = walk_index(d.map_dir, 1, records);
			}
			if (leaves != d.space.leaves) {
				why = "a page is mapped that no mapping has";
				return false;
			}
			if (d.frames_used != d.space.tables + table + owned[index(i)]) {
				why = "frames_used " + std::to_string(d.frames_used) + " is not " +
				      std::to_string(d.space.tables + table + owned[index(i)]);
				return false;
			}
		}
		std::set<mem::Pfn> all;
		for (const auto& [p, n] : maps) {
			all.insert(p);
		}
		for (const auto& [p, n] : holds) {
			all.insert(p);
		}
		for (const mem::Pfn p : all) {
			const uint32_t want = holds[p] + (maps[p] != 0);
			if (F::frame(p)->map_refs != maps[p] || F::frame(p)->sharers != want) {
				why = "a frame's units";
				return false;
			}
		}
		return true;
	}
	bool all_back(bool reap = true)
	{
		// What the reap will do first: a mapping of a domain's own object holds the domain.
		for (uint32_t i = 0; i < domains.size(); i++) {
			while (reap && !Vm::teardown_step(domain(i))) {
			}
			close(domains[i], false);
		}
		k.reclaim_all();
		obj::table_release<HostKernel::World>(root);
		return k.slots_out(obj::Kind::memory) == 0 && k.slots_out(obj::Kind::domain) == 0 &&
		       k.frames_out == k.frames_at_start;
	}
};

} // namespace

// §6's rows for the four calls, from U-mode.
KAOS_HOST_TEST(vm, rows, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m, KAOS_AUTH_MINT_EXEC);
	struct Row {
		std::function<UserStep()> step;
		uint32_t want;
		const char* what;
		std::function<void(uint64_t)> then = {};
	};
	constexpr uint64_t kAt = 0x200000, kFixed = KAOS_MAP_FIXED;
	uint64_t h = 0, exec = 0, read_only = 0, weak = 0;
	const auto create = [](uint64_t pages, uint64_t flags = 0, uint64_t max = 0) {
		return [=] { return user_call(KAOS_SYS_MEM_CREATE, pages, flags, max); };
	};
	const auto map = [&](const uint64_t& o, uint64_t first, uint64_t pages, uint64_t at,
	                     uint64_t prot) {
		return [&r, &o, first, pages, at, prot] {
			return user_call(KAOS_SYS_VM_MAP, r.self, o, first, pages, at, prot);
		};
	};
	const auto unmap = [&](uint64_t at, uint64_t pages) {
		return [&r, at, pages] { return user_call(KAOS_SYS_VM_UNMAP, r.self, at, pages); };
	};
	const auto protect = [&](uint64_t at, uint64_t pages, uint64_t prot) {
		return [&r, at, pages, prot] {
			return user_call(KAOS_SYS_VM_PROTECT, r.self, at, pages, prot);
		};
	};
	const uint64_t top = sv::user_top(r.d->space.levels), last = top - 3 * kPage;
	std::vector<Row> rows = {
	    {create(0), KAOS_INVALID, "no pages"},
	    {create(1, 1 << 9), KAOS_INVALID, "an unknown flag"},
	    {create(1, KAOS_MEM_SEALED), KAOS_INVALID, "SEALED"},
	    {create(1, KAOS_MEM_ATTR_MASK), KAOS_INVALID, "no such attribute"},
	    {create(mem::kMemMaxPages + 1), KAOS_INVALID, "too large"},
	    {create(4, KAOS_MEM_RESIZABLE, 3), KAOS_INVALID, "max below size"},
	    {create(4, KAOS_MEM_RESIZABLE | KAOS_MEM_EAGER, 8), KAOS_INVALID, "resizable, eager"},
	    {create(4, KAOS_MEM_RESIZABLE | KAOS_MEM_EXEC, 8), KAOS_INVALID, "resizable, exec"},
	    {create(4, KAOS_MEM_EXEC | KAOS_MEM_PAGED), KAOS_INVALID, "exec, paged"},
	    {create(4, KAOS_MEM_CONTIGUOUS), KAOS_UNSUPPORTED, "contiguous"},
	    {create(4, KAOS_MEM_ATTR_UNCACHED), KAOS_UNSUPPORTED, "uncached"},
	    {create(8), KAOS_OK, "zero", [&](uint64_t v) { h = v; }},
	    {create(200, KAOS_MEM_EXEC), KAOS_OK, "exec, in steps", [&](uint64_t v) { exec = v; }},
	    {[&] { return user_call(KAOS_SYS_CAP_COPY, h, KAOS_RIGHT_MAP_READ, 0); }, KAOS_OK, "copy",
		 [&](uint64_t v) { read_only = v; }},
	    {[&] { return user_call(KAOS_SYS_CAP_INFO, exec, kOut); }, KAOS_OK, "info",
		 [&](uint64_t) {
		     const auto& i = r.at<kaos_cap_info>(kOut);
		     CHECK(i.aux0 == 200 && i.aux1 == KAOS_MEM_EXEC);
	     }},
	    {[&] { return user_call(KAOS_SYS_VM_MAP, h, h, 0, 1, kAt, R); }, KAOS_BAD_HANDLE,
		 "not a domain"},
	    {[&] { return user_call(KAOS_SYS_VM_MAP, weak, h, 0, 1, kAt, R); }, KAOS_NO_RIGHTS,
		 "no MANAGE"},
	    {map(r.me, 0, 1, kAt, R), KAOS_BAD_HANDLE, "not a Memory"},
	    {map(read_only, 0, 1, kAt, RW), KAOS_NO_RIGHTS, "write without MAP_WRITE"},
	    {map(h, 0, 1, kAt, RX), KAOS_NO_RIGHTS, "execute without MAP_EXEC"},
	    {map(exec, 0, 1, kAt, RW | X), KAOS_INVALID, "W and X"},
	    {map(exec, 0, 1, kAt, KAOS_PROT_WRITE | X), KAOS_INVALID, "W and X, no R"},
	    {map(h, 0, 1, kAt, KAOS_PROT_WRITE), KAOS_INVALID, "W without R"},
	    {map(h, 0, 1, kAt, 0), KAOS_INVALID, "no prot"},
	    {map(h, 0, 1, kAt, R | 8), KAOS_INVALID, "an unknown prot"},
	    {map(h, 0, 0, kAt, R), KAOS_INVALID, "no pages"},
	    {map(h, 0, 1, kAt + 8, R), KAOS_INVALID, "an unaligned hint"},
	    {map(h, 0, 1, 0, R | kFixed), KAOS_INVALID, "fixed at 0"},
	    {map(h, 0, 2, last, R | kFixed), KAOS_INVALID, "over the support page"},
	    {map(h, 0, ~0ull, kAt, R), KAOS_INVALID, "pages that wrap"},
	    {map(h, 8, 1, kAt, R), KAOS_OUT_OF_RANGE, "after the end"},
	    {map(h, ~0ull, 1, kAt, R), KAOS_OUT_OF_RANGE, "a first page that wraps"},
	    {map(h, 0, 8, kAt, RW | kFixed), KAOS_OK, "fixed", [&](uint64_t v) { CHECK(v == kAt); }},
	    {map(h, 0, 8, kAt + 7 * kPage, RW | kFixed), KAOS_CONFLICT, "over its last page"},
	    {map(h, 0, 1, kAt, RW), KAOS_OK, "a hint in use",
		 [&](uint64_t v) { CHECK(v == kAt + 8 * kPage); }},
	    {map(h, 0, 1, last, R | kFixed), KAOS_OK, "the last page there is"},
	    {map(exec, 0, 200, kAt + 0x100000, RX | kFixed), KAOS_OK, "exec"},
	    {protect(kAt, 9, X), KAOS_NO_RIGHTS, "above the handle's rights"},
	    {protect(kAt, 9, RW | X), KAOS_INVALID, "W and X"},
	    {protect(kAt, 10, R), KAOS_INVALID, "a gap in the range"},
	    {protect(kAt + 1, 1, R), KAOS_INVALID, "unaligned"},
	    {protect(kAt + 2 * kPage, 3, R), KAOS_OK, "the middle"},
	    {protect(kAt + 0x100000, 200, R), KAOS_OK, "exec to read"},
	    {unmap(kAt + 3 * kPage, 1), KAOS_OK, "a hole"},
	    {unmap(kAt + 3 * kPage, 1), KAOS_INVALID, "nothing there"},
	    {unmap(kAt, 0), KAOS_INVALID, "no pages"},
	    {unmap(kAt + 1, 1), KAOS_INVALID, "unaligned"},
	    {unmap(0, 1), KAOS_INVALID, "below the window"},
	    {unmap(kAt, 9), KAOS_OK, "across the hole"},
	};
	size_t at = 0;
	r.run([&](const Frame& f) -> UserStep {
		if (weak == 0) {
			r.give(r.d->header, KAOS_RIGHT_INSPECT, weak);
		} else {
			const uint64_t* a = &f.x[crucible::rv64::reg(10)];
			CHECK_MSG(a[0] == rows[at].want,
			          (rows[at].what + (": " + std::to_string(a[0]))).c_str());
			if (rows[at].then) {
				rows[at].then(a[1]);
			}
			at++;
		}
		if (at == rows.size()) {
			r.over = true;
			return leave();
		}
		return rows[at].step();
	});
	CHECK(at == rows.size());
	(void)m.run_until([&] { return r.d->live_threads == 0; }, 1000);
	CHECK(r.all_back());
}

// What a thread sees: zeros, its own stores, the same page in two places, and the end of a page
// that is not its to use. The kernel's copies fill pages as the thread's do.
KAOS_HOST_TEST(vm, faults, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m, KAOS_AUTH_LOG);
	constexpr uint64_t kA = 0x200000, kB = 0x800000;
	uint64_t h = 0, faulted = 0;
	uint32_t step = 0;
	r.k.on_fault = [&](uint32_t, ThreadSlot& t, const crucible::Cause& c) {
		faulted = c.address;
		r.over = true;
		Sched::exit_self(t, -1);
	};
	const auto map = [&](uint64_t first, uint64_t pages, uint64_t at, uint64_t prot) {
		return user_call(KAOS_SYS_VM_MAP, r.self, h, first, pages, at, prot | KAOS_MAP_FIXED);
	};
	r.run([&](const Frame& f) -> UserStep {
		const uint64_t a0 = f.x[crucible::rv64::reg(10)], a1 = f.x[crucible::rv64::reg(11)];
		switch (step++) {
		case 0:
			return user_call(KAOS_SYS_MEM_CREATE, 1000);
		case 1:
			h = a1;
			return map(0, 1000, kA, RW);
		case 2:
			CHECK(a0 == KAOS_OK);
			return map(500, 100, kB, R);
		case 3:
			CHECK(a0 == KAOS_OK && r.d->space.leaves == 2 /* the test's own */);
			return load(kB);
		case 4:
			CHECK(a0 == 0);
			return store(kA + 500 * kPage, 77);
		case 5:
			return load(kB);
		case 6:
			CHECK(a0 == 77);
			return user_call(KAOS_SYS_THREAD_INFO, r.me, kA + 600 * kPage - 16); // over two pages
		case 7:
			CHECK(a0 == KAOS_OK);
			return user_call(KAOS_SYS_LOG_WRITE, kB + 7 * kPage, 3); // not there yet
		case 8:
			CHECK(a0 == KAOS_OK && r.k.log == std::string(3, 0));
			return user_call(KAOS_SYS_THREAD_INFO, r.me, kB);
		case 9:
			CHECK_MSG(a0 == KAOS_BAD_ADDRESS, "a copy to a read-only page");
			return user_call(KAOS_SYS_VM_PROTECT, r.self, kA, 1000, uint64_t{R});
		case 10:
			CHECK(a0 == KAOS_OK);
			return load(kA + 500 * kPage);
		case 11:
			CHECK(a0 == 77);
			return user_call(KAOS_SYS_VM_PROTECT, r.self, kA, 1000, uint64_t{RW});
		case 12:
			CHECK(a0 == KAOS_OK);
			return store(kA + 500 * kPage, 78);
		case 13:
			return user_call(KAOS_SYS_VM_UNMAP, r.self, kA, 1000);
		case 14:
			CHECK(a0 == KAOS_OK);
			return user_call(KAOS_SYS_CAP_CLOSE, h); // the mapping holds the object
		case 15:
			CHECK(a0 == KAOS_OK);
			return load(kB);
		case 16:
			CHECK(a0 == 78);
			return store(kB, 1); // read-only: the end
		default:
			CHECK_MSG(false, "a store to a read-only page went on");
			r.over = true;
			return leave();
		}
	});
	CHECK(step == 17 && faulted == kB);
	(void)m.run_until([&] { return r.d->live_threads == 0; }, 1000);
	CHECK(r.all_back());
}

// Every reason a fault is not resolved, and a destroyed object: what was mapped stays, the rest is
// Bus.
KAOS_HOST_TEST(vm, fault_reasons, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 2);
	m.on_core(0, [&] {
		uint64_t h = 0, x = 0, va = 0, xva = 0;
		REQUIRE(b.create(b.index(0), 4, KAOS_MEM_RESIZABLE, 8, h) == KAOS_OK);
		REQUIRE(b.create(b.index(0), 2, KAOS_MEM_EXEC, 0, x) == KAOS_OK);
		CHECK(b.map(1, h, 0, 8, 0, false, RW, va) == KAOS_OK && va == kBase);
		CHECK(b.map(1, x, 0, 2, 0, false, X, xva) == KAOS_OK && xva == kBase + 8 * kPage);
		DomainSlot& d = b.domain(1);
		CHECK(Vm::fault(d, va + 3 * kPage, Access::Read) == Fault::Resolved);
		CHECK(Vm::fault(d, va + 4 * kPage, Access::Read) == Fault::Bus); // beyond the size
		CHECK(Vm::fault(d, va, Access::Execute) == Fault::Permission);
		CHECK(Vm::fault(d, xva, Access::Read) == Fault::Permission);
		CHECK(Vm::fault(d, xva, Access::Execute) == Fault::Resolved);
		CHECK(Vm::fault(d, xva + 2 * kPage, Access::Read) == Fault::Unmapped);
		CHECK(Vm::fault(d, 0, Access::Read) == Fault::Unmapped);
		CHECK(Vm::fault(b.domain(0), va, Access::Read) == Fault::Unmapped);
		b.k.refuse_after = 0;
		CHECK(Vm::fault(d, va + kPage, Access::Read) == Fault::NoMemory);
		b.k.refuse_after = -1;
		b.close(h, true);
		b.k.reclaim_all();
		CHECK(Vm::fault(d, va + 3 * kPage, Access::Write) == Fault::Resolved);
		CHECK(Vm::fault(d, va + kPage, Access::Read) == Fault::Bus);
		CHECK(b.unmap(1, va, 8) == KAOS_OK);
		b.close(x, false);
		CHECK(b.all_back());
	});
}

// Another core's TLB holds a page while its last mapping ends: the frame is not free before that
// core has let go (the machine checks every free against every TLB).
KAOS_HOST_TEST(vm, shootdown_before_free, MachineBuilder::qemu_virt().cores(2))
{
	HostKernel k(m, 2);
	obj::CapTable root{};
	uint64_t dh = 0, h = 0, va = 0;
	m.on_core(0, [&] {
		(void)obj::table_init<HostKernel::World>(root);
		(void)Threads::domain_create(0, 0, KAOS_RIGHTS_COMMON, root, k.koids[0], dh);
		Pinned d;
		REQUIRE(k.kernel.lookup(root, dh, 0, 0, d) == Status::ok && d.obj != nullptr);
		core::vm::ObjRef r{};
		REQUIRE(Vm::create(0, 1, 0, 0, k.koids[0], r) == Status::ok);
		(void)k.kernel.install(root, Vm::at(r).header, r.gen, Vm::rights_of(0), false, h);
		Pinned o;
		(void)k.kernel.lookup(root, h, 0, 0, o);
		CHECK(Vm::map(core::object::domain_of(*d.obj), o, 0, 1, 0, false, RW, va) == KAOS_OK);
	});
	Pinned d;
	REQUIRE(k.kernel.lookup(root, dh, 0, 0, d) == Status::ok && d.obj != nullptr);
	DomainSlot& dom = core::object::domain_of(*d.obj);
	m.on_core(1, [&] {
		k.tlb.switch_to(dom.space);
		CHECK(Vm::fault(dom, va, Access::Write) == Fault::Resolved);
		const uint64_t v = 5;
		CHECK(!m.user_copy_to(va, &v, 8));
	});
	uint32_t freed = 0, early = 0;
	k.after_free = [&] {
		freed++;
		early += !m.check_tlb().empty();
	};
	m.on_core(0, [&] {
		(void)k.kernel.cap_close(root, h, true); // the mapping's unit is the last
		k.reclaim_all();
		CHECK(Vm::unmap(dom, va, 1, false) == KAOS_OK);
	});
	k.after_free = {};
	CHECK(freed >= 2); // the index's node and the page
	CHECK_MSG(early == 0, "a core could still reach a freed frame");
}

// A thread killed while its Eager object is being filled: the object goes with it.
KAOS_HOST_TEST(vm, kill_filling, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	ThreadSlot* t = nullptr;
	uint64_t made = 0;
	const auto dispatch = r.k.on_call;
	r.k.on_call = [&](uint32_t c, ThreadSlot& who, Frame& f) {
		dispatch(c, who, f);
		if (who.step_index != 0 && ++made == 3) {
			t = &who;
			r.over = true;
		}
	};
	r.run([&](const Frame&) -> UserStep {
		return user_call(KAOS_SYS_MEM_CREATE, 5000, uint64_t{KAOS_MEM_EAGER});
	});
	REQUIRE(t != nullptr);
	CHECK(r.k.slots_out(obj::Kind::memory) == 1 &&
	      r.d->frames_used > uint64_t{3} * mem::kPageUnits);
	CHECK(r.all_back());
}

// §8.1's "Out of memory": each allocation along each call refused in turn; nothing is lost.
KAOS_HOST_TEST(vm, out_of_memory, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 1);
	m.on_core(0, [&] {
		uint32_t refused = 0;
		for (long n = 0; n < 160; n++) {
			b.k.refuse_after = n;
			uint64_t e = 0, z = 0, va = 0, vz = 0;
			std::vector<uint64_t> open;
			bool ok = b.create(b.index(0), 130, KAOS_MEM_EAGER, 0, e) == KAOS_OK;
			if (ok) {
				open.push_back(e);
			}
			ok = b.create(b.index(0), 600'000, 0, 0, z) == KAOS_OK && ok;
			if (z != 0) {
				open.push_back(z);
			}
			std::vector<std::set<uint64_t>> mapped(1);
			const auto use = [&](uint64_t h, uint64_t& at) {
				if (h != 0 && b.map(0, h, 0, 100, 0, false, RW, at) == KAOS_OK) {
					for (uint64_t i = 0; i < 100; i++) {
						mapped[0].insert(at + i * kPage);
					}
					const Fault f = Vm::fault(b.domain(0), at + 50 * kPage, Access::Write);
					CHECK(f == Fault::Resolved || f == Fault::NoMemory);
					ok = f == Fault::Resolved && ok;
					ok = b.protect(0, at + 10 * kPage, 10, R) == KAOS_OK && ok;
					const uint32_t s = b.unmap(0, at + 40 * kPage, 20);
					CHECK(s == KAOS_OK || s == KAOS_NO_MEMORY);
					ok = s == KAOS_OK && ok;
				} else {
					at = 0;
					ok = false;
				}
			};
			use(e, va);
			use(z, vz);
			b.k.reclaim_all(); // what a refused call had begun
			std::string why;
			if (!b.recount(mapped, open, why)) {
				std::fprintf(stderr, "allocation %ld: %s\n", n, why.c_str());
				CHECK_MSG(false, "the recount");
			}
			refused += !ok;
			b.k.refuse_after = -1;
			for (const uint64_t at : {va, vz}) {
				if (at != 0) {
					CHECK(b.unmap(0, at, 100) == KAOS_OK);
				}
			}
			for (const uint64_t h : open) {
				b.close(h, n % 2 == 0);
			}
			b.k.reclaim_all();
			CHECK(b.domain(0).space.leaves == 0);
		}
		CHECK(refused > 130 && refused < 160);
		CHECK(b.all_back());
	});
}

// A range that ends inside a record, when there is no frame for the second half's record: nothing
// in it is unmapped.
KAOS_HOST_TEST(vm, refused_unmap, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 1);
	m.on_core(0, [&] {
		uint64_t h = 0, va = 0;
		REQUIRE(b.create(0, 4, 0, 0, h) == KAOS_OK);
		for (uint32_t i = 1; i < core::vm::kLeafRecords; i++) { // the first leaf's last record too
			REQUIRE(b.map(0, h, 0, 4, 0, false, RW, va) == KAOS_OK);
		}
		b.k.refuse_after = 0;
		CHECK(b.unmap(0, va - 8 * kPage, 10) == KAOS_NO_MEMORY);
		b.k.refuse_after = -1;
		CHECK(b.domain(0).map_count == core::vm::kLeafRecords - 1);
		CHECK(Vm::fault(b.domain(0), va - 8 * kPage, Access::Write) == Fault::Resolved);
		CHECK(b.unmap(0, va - 8 * kPage, 10) == KAOS_OK);
		CHECK(Vm::fault(b.domain(0), va + kPage, Access::Read) == Fault::Unmapped);
		CHECK(Vm::fault(b.domain(0), va + 2 * kPage, Access::Read) == Fault::Resolved);
		b.close(h, false);
		CHECK(b.all_back());
	});
}

// Random calls in three domains against a page-by-page picture.
KAOS_HOST_TEST(vm, random, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 3);
	std::mt19937_64 rng(kt_.seed + 1);
	constexpr uint64_t kWindow = 512; // pages, from kBase
	struct Page {
		uint64_t object = 0; // a number of ours, 0: unmapped
		uint64_t page = 0;
		uint8_t prot = 0, most = 0;
	};
	struct Object {
		uint64_t h, id, size, max;
		bool exec;
	};
	std::vector<std::array<Page, kWindow>> want(3);
	std::vector<Object> objects;
	std::set<uint64_t> alive;
	uint64_t next_id = 1;
	std::map<std::string, uint32_t> did;
	const auto live_page = [&](const Page& p) {
		if (!alive.contains(p.object)) {
			return false;
		}
		for (const Object& o : objects) {
			if (o.id == p.object) {
				return p.page < o.size;
			}
		}
		return true; // no handle, but mapped: Zero objects without a handle keep their size
	};
	std::map<uint64_t, uint64_t> sizes;
	m.on_core(0, [&] {
		std::set<uint64_t> window;
		for (uint64_t i = 0; i < kWindow; i++) {
			window.insert(kBase + i * kPage);
		}
		const std::vector<std::set<uint64_t>> mapped(3, window);
		for (uint32_t n = 0; n < 30'000; n++) {
			const uint32_t di = uint32_t(rng() % 3);
			auto& pages = want[di];
			const uint64_t at = rng() % kWindow;
			const uint64_t len = 1 + rng() % std::min(kWindow - at, rng() % 4 == 0 ? kWindow : 12);
			const uint64_t va = kBase + at * kPage;
			switch (rng() % 12) {
			case 0: { // create
				if (objects.size() >= 12) {
					break;
				}
				Object o{};
				o.exec = rng() % 3 == 0;
				o.size = 1 + rng() % 700;
				const uint64_t flags = o.exec      ? uint64_t{KAOS_MEM_EXEC}
				                       : rng() % 2 ? uint64_t{KAOS_MEM_RESIZABLE}
				                                   : 0;
				o.size = o.exec ? 1 + o.size % 90 : o.size;
				o.max = (flags & KAOS_MEM_RESIZABLE) != 0 ? o.size + rng() % 20 : o.size;
				CHECK(b.create(b.index(uint32_t(rng() % 3)), o.size, flags, o.max, o.h) == KAOS_OK);
				o.id = next_id++;
				alive.insert(o.id);
				sizes[o.id] = o.size;
				objects.push_back(o);
				did["create"]++;
				break;
			}
			case 1: { // close or destroy
				if (objects.empty() || rng() % 2 == 0) {
					break;
				}
				const size_t i = rng() % objects.size();
				const bool destroy = rng() % 2 == 0;
				if (destroy) {
					alive.erase(objects[i].id);
				}
				b.close(objects[i].h, destroy);
				objects.erase(objects.begin() + long(i));
				did["close"]++;
				break;
			}
			case 2:
			case 3:
			case 4: { // map
				if (objects.empty()) {
					break;
				}
				const Object& o = objects[rng() % objects.size()];
				const uint64_t first = rng() % (o.max + 2);
				const uint8_t prot = o.exec ? (rng() % 2 ? RX : RW) : (rng() % 3 ? RW : R);
				bool room = true;
				for (uint64_t i = at; room && i < at + len; i++) {
					room = pages[i].object == 0;
				}
				uint64_t got = 0;
				const uint32_t s = b.map(di, o.h, first, len, va, true, prot, got);
				const uint32_t expect = first + len > o.max ? KAOS_OUT_OF_RANGE
				                        : !room             ? KAOS_CONFLICT
				                                            : KAOS_OK;
				CHECK(s == expect);
				if (s == KAOS_OK) {
					for (uint64_t i = 0; i < len; i++) {
						pages[at + i] = {o.id, first + i, prot, uint8_t(o.exec ? RW | X : RW)};
					}
					did["map"]++;
				}
				break;
			}
			case 5: { // unmap
				bool any = false;
				for (uint64_t i = at; i < at + len; i++) {
					any = any || pages[i].object != 0;
					pages[i] = {};
				}
				CHECK(b.unmap(di, va, len) == (any ? KAOS_OK : KAOS_INVALID));
				did["unmap"] += any;
				break;
			}
			case 6: { // protect
				const uint8_t prot = std::array{R, RW, RX, X}[rng() % 4];
				const uint64_t some = std::min<uint64_t>(len, 1 + rng() % 4);
				bool all = true, may = true;
				for (uint64_t i = at; i < at + some; i++) {
					all = all && pages[i].object != 0;
					may = may && (prot & ~uint32_t{pages[i].most}) == 0;
				}
				const uint32_t s = b.protect(di, va, some, prot);
				CHECK(s == (!all ? KAOS_INVALID : !may ? KAOS_NO_RIGHTS : KAOS_OK));
				if (s == KAOS_OK) {
					for (uint64_t i = at; i < at + some; i++) {
						pages[i].prot = prot;
					}
					did["protect"]++;
				}
				break;
			}
			default: { // touch
				const auto access = Access(rng() % 3);
				const Page& p = pages[at];
				const uint8_t need = access == Access::Write     ? KAOS_PROT_WRITE
				                     : access == Access::Execute ? KAOS_PROT_EXEC
				                                                 : KAOS_PROT_READ;
				const bool there = sv::translate(b.domain(di).space, b.k.phys, va).ok;
				const Fault f = Vm::fault(b.domain(di), va, access);
				const Fault expect = p.object == 0                              ? Fault::Unmapped
				                     : (p.prot & need) == 0                     ? Fault::Permission
				                     : live_page(p) && p.page < sizes[p.object] ? Fault::Resolved
				                     : there                                    ? f
				                                                                : Fault::Bus;
				CHECK(f == expect);
				CHECK(!there || p.object != 0);
				if (f == Fault::Resolved) {
					const auto t = sv::translate(b.domain(di).space, b.k.phys, va);
					CHECK(t.ok && ((t.pte & crucible::PTE_W) != 0) == (p.prot == RW) &&
					      ((t.pte & crucible::PTE_X) != 0) == ((p.prot & X) != 0));
					// One frame for a page of an object, wherever it is mapped.
					auto* word = reinterpret_cast<uint64_t*>(m.phys(t.pa & ~(kPage - 1), 4096));
					const uint64_t mark = p.object << 32 | (p.page + 1);
					CHECK_MSG(*word == 0 || *word == mark, "a page has another's contents");
					*word = mark;
					did["touch"]++;
				}
			}
			}
			if (n % 16 == 0) {
				b.k.reclaim_all();
				std::vector<uint64_t> open;
				open.reserve(objects.size());
				bool closed_mapped = false; // an object without a handle: not in `open`
				for (const Object& o : objects) {
					open.push_back(o.h);
				}
				for (const auto& d : want) {
					for (const Page& p : d) {
						closed_mapped =
						    closed_mapped ||
						    (p.object != 0 && std::ranges::none_of(objects, [&](const Object& o) {
							     return o.id == p.object;
						     }));
					}
				}
				std::string why;
				if (!closed_mapped && !b.recount(mapped, open, why)) {
					std::fprintf(stderr, "call %u: %s\n", n, why.c_str());
					CHECK_MSG(false, "the recount");
					return;
				}
				did["recount"] += !closed_mapped;
			}
			if (n % 400 == 399) { // so that recounts happen
				for (uint32_t i = 0; i < 3; i++) {
					(void)b.unmap(i, kBase, kWindow);
					CHECK(b.domain(i).map_count == 0 && b.domain(i).space.leaves == 0);
					want[i] = {};
				}
			}
		}
		for (const char* what :
		     {"create", "close", "map", "unmap", "protect", "touch", "recount"}) {
			CHECK_MSG(did[what] > 80, what);
		}
		for (const Object& o : objects) {
			b.close(o.h, false);
		}
		CHECK(b.all_back());
	});
}

// §4.2: a count is refused at its limit and is then as it was.
KAOS_HOST_TEST(vm, count_limit, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 1);
	m.on_core(0, [&] {
		uint64_t h = 0;
		REQUIRE(b.create(0, 1, 0, 0, h) == KAOS_OK);
		b.k.count_limit = 5;
		uint32_t mapped = 0;
		std::vector<uint64_t> at;
		for (uint32_t i = 0; i < 9; i++) {
			uint64_t va = 0;
			REQUIRE(b.map(0, h, 0, 1, 0, false, RW, va) == KAOS_OK);
			at.push_back(va);
			mapped += Vm::fault(b.domain(0), va, Access::Read) == Fault::Resolved;
		}
		MemorySlot& o = core::vm::memory_of(b.named(h));
		std::map<mem::Pfn, uint32_t> pages;
		(void)walk_index(o.root, o.height, pages);
		REQUIRE(pages.size() == 1);
		const mem::Frame& f = *F::frame(pages.begin()->first);
		CHECK_MSG(mapped == 5 && f.map_refs == 5 && f.sharers == 2, "a refused count stayed");
		for (const uint64_t va : at) {
			CHECK(b.unmap(0, va, 1) == KAOS_OK);
		}
		CHECK(f.map_refs == 0 && f.sharers == 1);
		b.close(h, false);
		CHECK(b.all_back());
	});
}

// The table of records grows, fills and is used again; a domain ends with its mappings in place.
KAOS_HOST_TEST(vm, many_records, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 1);
	m.on_core(0, [&] {
		uint64_t h = 0, va = 0;
		REQUIRE(b.create(0, 1, 0, 0, h) == KAOS_OK);
		uint32_t n = 0, s;
		while ((s = b.map(0, h, 0, 1, 0, false, R, va)) == KAOS_OK) {
			n++;
		}
		CHECK(s == KAOS_LIMIT && n == core::vm::kMapsPerDomain - 1);
		CHECK(b.unmap(0, kBase + 77 * kPage, 5) == KAOS_OK);
		CHECK(b.map(0, h, 0, 1, kBase, false, R, va) == KAOS_OK && va == kBase + 77 * kPage);
		CHECK(b.domain(0).map_count == n - 4);
		(void)Vm::fault(b.domain(0), kBase, Access::Read);
		b.close(h, false);
		CHECK(b.all_back(false));
	});
}
