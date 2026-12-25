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
		// NOLINTNEXTLINE(clang-analyzer-core.uninitialized.UndefReturn): a handle that is there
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
	uint32_t slice(uint32_t owner, uint64_t of, uint64_t first, uint64_t pages, uint64_t& h)
	{
		Pinned p = pinned(of);
		core::vm::ObjRef r{};
		if (const uint32_t s = Vm::slice(owner, p, first, pages, k.koids[0], r); s != KAOS_OK) {
			return s;
		}
		const Status s = k.kernel.install(root, Vm::at(r).header, r.gen, p.rights, false, h);
		if (s != Status::ok) {
			Vm::abandon(r);
		}
		return uint32_t(s);
	}
	uint32_t map(uint32_t d, uint64_t h, uint64_t first, uint64_t pages, uint64_t at, bool fixed,
	             uint8_t prot, uint64_t& va)
	{
		Pinned p = pinned(h);
		bool prefill = false;
		uint32_t s = Vm::map(domain(d), p, first, pages, at, fixed, prot, va, prefill);
		if (s != KAOS_OK || !prefill) {
			return s;
		}
		uint64_t next = va;
		while ((s = Vm::map_fill(domain(d), p, next, va + pages * kPage)) == core::vm::kAgain) {
		}
		if (s != KAOS_OK) {
			(void)unmap(d, va, pages);
		}
		return s;
	}
	uint32_t resize(uint64_t h, uint64_t pages)
	{
		Pinned p = pinned(h);
		uint64_t old = 0;
		uint32_t s;
		for (bool mine = false;
		     (s = Vm::resize(core::vm::memory_of(*p.obj), pages, mine, old)) == core::vm::kAgain;
		     mine = true) {
		}
		return s;
	}
	uint32_t seal(uint64_t h)
	{
		Pinned p = pinned(h);
		uint32_t s;
		for (bool mine = false;
		     (s = Vm::seal(core::vm::memory_of(*p.obj), mine)) == core::vm::kAgain; mine = true) {
		}
		return s;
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
			const uint64_t want = d.space.tables + table + d.table.leaves + 1 + owned[index(i)];
			if (d.frames_used != want) {
				why = "frames_used " + std::to_string(d.frames_used) + " is not " +
				      std::to_string(want);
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
	uint64_t h = 0, exec = 0, read_only = 0, weak = 0, grow = 0, eager = 0, part = 0;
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
	const auto resize = [](const uint64_t& o, uint64_t pages) {
		return [&o, pages] { return user_call(KAOS_SYS_MEM, KAOS_MEM_OP_RESIZE, o, pages); };
	};
	const auto seal = [](const uint64_t& o) {
		return [&o] { return user_call(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, o); };
	};
	const auto sync = [](const uint64_t& d, uint64_t va, uint64_t length) {
		return [&d, va, length] {
			return user_call(KAOS_SYS_MEM, KAOS_MEM_OP_SYNC_ICACHE, d, va, length);
		};
	};
	const auto slice = [](const uint64_t& o, uint64_t first, uint64_t pages, uint64_t rights) {
		return [&o, first, pages, rights] {
			return user_call(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, o, first, pages, rights);
		};
	};
	constexpr uint64_t kRead = KAOS_RIGHT_MAP_READ, kManage = KAOS_RIGHT_MANAGE;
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
	    {create(4, KAOS_MEM_EXEC | KAOS_MEM_PAGED), KAOS_BAD_HANDLE,
		 "exec, paged: its pager first"},
	    {create(4, KAOS_MEM_ATTR_UNCACHED), KAOS_UNSUPPORTED, "uncached, without Svpbmt"},
	    {create(4, KAOS_MEM_CONTIGUOUS | KAOS_MEM_RESIZABLE, 4), KAOS_INVALID, "a run that grows"},
	    {create(4, KAOS_MEM_CONTIGUOUS | KAOS_MEM_EXEC), KAOS_INVALID, "a run of code"},
	    {create(4, KAOS_MEM_ATTR_UNCACHED | KAOS_MEM_EXEC), KAOS_INVALID, "uncached code"},
	    {create(4, KAOS_MEM_CONTIGUOUS, mem::kMaxOrder + 1), KAOS_INVALID, "too much alignment"},
	    {create(uint64_t{1} << 19, KAOS_MEM_CONTIGUOUS), KAOS_NO_MEMORY, "too long a run"},
	    {create(4, KAOS_MEM_WITHIN_REACH), KAOS_BAD_HANDLE, "within no stream's reach"},
	    {create(4, KAOS_MEM_CONTIGUOUS), KAOS_OK, "contiguous"},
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
	    {create(300, KAOS_MEM_RESIZABLE, 1000), KAOS_OK, "resizable",
		 [&](uint64_t v) { grow = v; }},
	    {create(3, KAOS_MEM_EAGER), KAOS_OK, "eager", [&](uint64_t v) { eager = v; }},
	    {resize(r.me, 1), KAOS_BAD_HANDLE, "resize: not a Memory"},
	    {resize(h, 1), KAOS_NO_RIGHTS, "resize: no RESIZE right"},
	    {resize(grow, 1001), KAOS_OUT_OF_RANGE, "resize: above max"},
	    {resize(grow, 1000), KAOS_OK, "grow", [&](uint64_t v) { CHECK(v == 300); }},
	    {map(grow, 0, 1000, kAt + 0x2000000, RW | kFixed), KAOS_OK, "all of it"},
	    {[&] { return store(kAt + 0x2000000 + 999 * kPage, 5); }, 0, "", {}},
	    {resize(grow, 10), KAOS_OK, "shrink", [&](uint64_t v) { CHECK(v == 1000); }},
	    {resize(grow, 0), KAOS_OK, "to nothing", [&](uint64_t v) { CHECK(v == 10); }},
	    {resize(grow, 200), KAOS_OK, "and back", [&](uint64_t v) { CHECK(v == 0); }},
	    {seal(read_only), KAOS_NO_RIGHTS, "seal: no MANAGE"},
	    {seal(exec), KAOS_INVALID, "seal: exec"},
	    {slice(r.me, 0, 1, kRead), KAOS_BAD_HANDLE, "slice: not a Memory"},
	    {slice(h, 0, 1, kRead), KAOS_INVALID, "slice: pages that may not be there"},
	    {slice(exec, 0, 1, kRead), KAOS_INVALID, "slice: exec"},
	    {slice(eager, 0, 0, kRead), KAOS_INVALID, "slice: no pages"},
	    {slice(eager, 0, 1, uint64_t{1} << 40), KAOS_INVALID, "slice: no such right"},
	    {slice(eager, 0, 1, kRead | KAOS_RIGHT_MAP_EXEC), KAOS_NO_RIGHTS, "slice: a right more"},
	    {slice(eager, 1, 3, kRead), KAOS_OUT_OF_RANGE, "slice: over the end"},
	    {slice(eager, ~0ull, 2, kRead), KAOS_OUT_OF_RANGE, "slice: a first page that wraps"},
	    {slice(eager, 1, 2, kRead | kManage), KAOS_OK, "slice", [&](uint64_t v) { part = v; }},
	    {slice(part, 0, 3, kRead), KAOS_OUT_OF_RANGE, "slice: over its slice's end"},
	    {seal(part), KAOS_INVALID, "seal: a slice"},
	    {resize(part, 1), KAOS_NO_RIGHTS, "resize: a slice"},
	    {map(part, 0, 2, kAt, RW), KAOS_NO_RIGHTS, "write to a slice made to read"},
	    {map(part, 1, 2, kAt, R), KAOS_OUT_OF_RANGE, "past a slice, within its parent"},
	    {map(part, 0, 2, kAt + 0x3000000, R | kFixed), KAOS_OK, "a slice"},
	    {seal(eager), KAOS_OK, "seal: eager"},
	    {seal(grow), KAOS_OK, "seal"},
	    {seal(grow), KAOS_OK, "sealed already"},
	    {resize(grow, 100), KAOS_INVALID, "resize: sealed"},
	    {[&] { return user_call(KAOS_SYS_CAP_INFO, grow, kOut); }, KAOS_OK, "info, sealed",
		 [&](uint64_t) {
		     const auto& i = r.at<kaos_cap_info>(kOut);
		     CHECK(i.aux0 == 200 && i.aux1 == KAOS_MEM_SEALED);
	     }},
	    {map(grow, 100, 200, kAt + 0x1000000, R | kFixed), KAOS_OK, "sealed, past its size",
		 [&](uint64_t) {
		     CHECK(sv::translate(r.d->space, r.k.phys, kAt + 0x1000000 + 99 * kPage).ok);
		     CHECK(!sv::translate(r.d->space, r.k.phys, kAt + 0x1000000 + 100 * kPage).ok);
	     }},
	    {sync(h, kAt, 8), KAOS_BAD_HANDLE, "sync: not a domain"},
	    {sync(weak, kAt, 8), KAOS_NO_RIGHTS, "sync: no MANAGE"},
	    {sync(r.self, kAt, ~0ull), KAOS_INVALID, "sync: a length that wraps"},
	    {sync(r.self, top, 8), KAOS_INVALID, "sync: above the window"},
	    {sync(r.self, kAt, 0), KAOS_OK, "sync: nothing"},
	    {sync(r.self, kAt + 6, 100), KAOS_OK, "sync"},
	};
	size_t at = 0;
	r.run([&](const Frame& f) -> UserStep {
		if (weak == 0) {
			r.give(r.d->header, KAOS_RIGHT_INSPECT, weak);
		} else {
			const uint64_t* a = &f.x[crucible::rv64::reg(10)];
			if (*rows[at].what != 0 && a[0] != rows[at].want) { // else a store: no answer
				std::fprintf(stderr, "%s: %llu\n", rows[at].what,
				             static_cast<unsigned long long>(a[0]));
				CHECK_MSG(false, "a row");
			}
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
		bool prefill = true;
		CHECK(Vm::map(core::object::domain_of(*d.obj), o, 0, 1, 0, false, RW, va, prefill) ==
		          KAOS_OK &&
		      !prefill);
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
		if (who.step_kind == core::sched::StepKind::Create && ++made == 3) {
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

// A shrink under mappings in three domains: every page above the new size goes, a touch there is
// Bus, and after growing back it is a new page. The bigger object takes the walk many steps.
KAOS_HOST_TEST(vm, shrink, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 3);
	m.on_core(0, [&] {
		constexpr uint64_t kSize = 1500, kLeft = 700;
		uint64_t h = 0;
		REQUIRE(b.create(b.index(0), kSize, KAOS_MEM_RESIZABLE, kSize, h) == KAOS_OK);
		std::vector<std::set<uint64_t>> mapped(3);
		std::array<uint64_t, 3> va{};
		for (uint32_t i = 0; i < 3; i++) {
			REQUIRE(b.map(i, h, 0, kSize, 0, false, RW, va[i]) == KAOS_OK);
			for (uint64_t p = 0; p < kSize; p++) {
				mapped[i].insert(va[i] + p * kPage);
				if (p % (i + 1) == 0) {
					CHECK(Vm::fault(b.domain(i), va[i] + p * kPage, Access::Write) ==
					      Fault::Resolved);
				}
			}
			CHECK(b.protect(i, va[i] + 600 * kPage, 200, R) == KAOS_OK); // records of its own
		}
		const uint64_t before = b.k.frames_out;
		CHECK(b.resize(h, kLeft) == KAOS_OK);
		CHECK(before - b.k.frames_out >= kSize - kLeft);
		std::string why;
		CHECK(b.recount(mapped, {h}, why));
		for (uint32_t i = 0; i < 3; i++) {
			CHECK(b.domain(i).space.leaves == (kLeft + i) / (i + 1));
			CHECK(Vm::fault(b.domain(i), va[i] + kLeft * kPage, Access::Read) == Fault::Bus);
			CHECK(Vm::fault(b.domain(i), va[i] + (kLeft - 1) * kPage, Access::Read) ==
			      Fault::Resolved);
		}
		CHECK(b.resize(h, kSize) == KAOS_OK);
		CHECK(Vm::fault(b.domain(2), va[2] + kLeft * kPage, Access::Read) == Fault::Resolved);
		CHECK(b.recount(mapped, {h}, why));
		b.close(h, false);
		CHECK(b.all_back());
	});
}

// A thread killed in the middle of a shrink: the object has its old size, some of its pages are
// zero again, and the next shrink is not refused and leaves nothing behind.
KAOS_HOST_TEST(vm, shrink_killed, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 1);
	m.on_core(0, [&] {
		constexpr uint64_t kSize = 400;
		uint64_t h = 0, va = 0, old = 0;
		REQUIRE(b.create(b.index(0), kSize, KAOS_MEM_RESIZABLE, kSize, h) == KAOS_OK);
		REQUIRE(b.map(0, h, 0, kSize, 0, false, RW, va) == KAOS_OK);
		const auto each = [&](const auto& f) {
			for (uint64_t p = 0; p < kSize; p++) {
				CHECK(Vm::fault(b.domain(0), va + p * kPage, Access::Write) == Fault::Resolved);
				const auto t = sv::translate(b.domain(0).space, b.k.phys, va + p * kPage);
				f(p, *reinterpret_cast<uint64_t*>(m.phys(t.pa & ~(kPage - 1), 4096)));
			}
		};
		MemorySlot& o = core::vm::memory_of(b.named(h));
		uint32_t steps = 0;
		for (uint32_t stop = 1; stop < 40; stop++) {
			each([](uint64_t p, uint64_t& word) { word = p + 1; });
			uint32_t s = KAOS_OK;
			uint32_t n = 0;
			for (; n < stop; n++) {
				s = Vm::resize(o, 3, n != 0, old);
				if (s != core::vm::kAgain) {
					break;
				}
				CHECK(Vm::seal(o, false) == KAOS_BUSY);
				CHECK(Vm::fault(b.domain(0), va + 3 * kPage, Access::Read) == Fault::Bus);
			}
			if (s == KAOS_OK) {
				steps = n;
				break;
			}
			auto t = std::make_unique<ThreadSlot>();
			t->step_kind = core::sched::StepKind::Operate;
			t->step_index = Threads::index_of(o.header);
			t->step_gen = obj::generation(o.header.state);
			Vm::step_abandon(*t);
			const uint64_t left_at = o.size;
			CHECK(b.resize(h, 3) == KAOS_OK && b.resize(h, kSize) == KAOS_OK);
			uint32_t stale = 0;
			each([&](uint64_t p, uint64_t& word) { stale += word != (p < 3 ? p + 1 : 0); });
			CHECK_MSG(stale == 0, "a page came back with what it held before the shrink");
			CHECK_MSG(left_at == kSize, "a shrink that was not finished changed the size");
		}
		CHECK(steps > 6);
		b.close(h, false);
		CHECK(b.all_back());
	});
}

// K.51: sealed memory never wants for a page in a domain that has it mapped, before or after the
// seal, once its owner has destroyed it and been killed.
KAOS_HOST_TEST(vm, sealed_after_destroy, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 2);
	m.on_core(0, [&] {
		constexpr uint64_t kSize = 700;
		uint64_t h = 0, before = 0, after = 0;
		REQUIRE(b.create(b.index(0), kSize, 0, 0, h) == KAOS_OK);
		REQUIRE(b.map(1, h, 0, kSize, 0, false, RW, before) == KAOS_OK);
		CHECK(Vm::fault(b.domain(1), before + 9 * kPage, Access::Write) == Fault::Resolved);
		CHECK(b.seal(h) == KAOS_OK);
		REQUIRE(b.map(1, h, 0, kSize, 0, false, R, after) == KAOS_OK);
		b.close(h, true);
		CHECK(HostKernel::Sched::Reap::kill(b.domain(0), 0) == Status::ok);
		b.k.reclaim_all();
		CHECK(b.domain(0).life == core::object::Life::reaped);
		uint32_t wanting = 0;
		for (uint64_t p = 0; p < kSize; p++) {
			const auto w = sv::translate(b.domain(1).space, b.k.phys, before + p * kPage);
			const auto r = sv::translate(b.domain(1).space, b.k.phys, after + p * kPage);
			constexpr uint64_t kSet = crucible::PTE_A | crucible::PTE_D;
			wanting += !w.ok || !r.ok || w.pa != r.pa || (w.pte & kSet) != kSet;
		}
		CHECK_MSG(wanting == 0, "a sealed page would fault");
		CHECK(b.all_back());
	});
}

// A slice is a view: the parent's frames, held while the slice lives and gone when the parent is
// destroyed, but for what is mapped.
KAOS_HOST_TEST(vm, slice, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 2);
	m.on_core(0, [&] {
		for (const bool sealed : {false, true}) {
			for (const bool destroy : {false, true}) {
				constexpr uint64_t kSize = 700, kFirst = 510, kPages = 100, kIn = 7;
				uint64_t h = 0, part = 0, inner = 0, whole = 0, va = 0, more = 0;
				REQUIRE(b.create(b.index(0), kSize, sealed ? 0 : KAOS_MEM_EAGER, 0, h) == KAOS_OK);
				CHECK(!sealed || b.slice(b.index(0), h, 0, 1, part) == KAOS_INVALID);
				CHECK(!sealed || b.seal(h) == KAOS_OK);
				REQUIRE(b.map(0, h, 0, kSize, 0, false, RW, whole) == KAOS_OK);
				const long before = long(b.k.frames_out);
				REQUIRE(b.slice(b.index(1), h, kFirst, kPages, part) == KAOS_OK);
				REQUIRE(b.slice(b.index(1), part, kIn, 20, inner) == KAOS_OK);
				CHECK(long(b.k.frames_out) == before);
				CHECK(core::vm::memory_of(b.named(inner)).other_first == kFirst + kIn);
				b.close(part, false); // the inner one is a view of the parent, not of this
				REQUIRE(b.map(1, inner, 1, 19, 0, false, R, va) == KAOS_OK);
				CHECK(b.domain(1).space.leaves == (sealed ? 19 : 0));
				const auto same = [&](uint64_t n) {
					const uint64_t there = whole + (kFirst + kIn + 1 + n) * kPage;
					CHECK(Vm::fault(b.domain(0), there, Access::Write) == Fault::Resolved);
					CHECK(Vm::fault(b.domain(1), va + n * kPage, Access::Read) == Fault::Resolved);
					const auto x = sv::translate(b.domain(0).space, b.k.phys, there);
					const auto y = sv::translate(b.domain(1).space, b.k.phys, va + n * kPage);
					CHECK_MSG(x.ok && y.ok && x.pa == y.pa, "a slice's page is not its parent's");
				};
				same(0);
				same(18);
				CHECK(b.unmap(0, whole, kSize) == KAOS_OK);
				b.close(h, destroy);
				b.k.reclaim_all();
				CHECK(Vm::fault(b.domain(1), va + 18 * kPage, Access::Read) == Fault::Resolved);
				CHECK(Vm::fault(b.domain(1), va + 5 * kPage, Access::Read) ==
				      (sealed || !destroy ? Fault::Resolved : Fault::Bus));
				const uint32_t s = b.map(1, inner, 0, 20, 0, false, R, more);
				CHECK(s == (sealed && destroy ? KAOS_REVOKED : KAOS_OK));
				uint64_t none = 0;
				CHECK(!destroy || b.slice(b.index(1), inner, 0, 1, none) == KAOS_REVOKED);
				CHECK(b.unmap(1, va, 19) == KAOS_OK);
				CHECK(s != KAOS_OK || b.unmap(1, more, 20) == KAOS_OK);
				b.close(inner, false);
				b.k.reclaim_all();
			}
		}
		// Its parent's count at the ceiling, and no slot left.
		uint64_t h = 0, part = 0;
		REQUIRE(b.create(b.index(0), 1, KAOS_MEM_EAGER, 0, h) == KAOS_OK);
		obj::ObjectHeader& o = b.named(h);
		const uint32_t refs = std::exchange(o.refs, obj::ref_limit_of<HostKernel::World>());
		CHECK(b.slice(0, h, 0, 1, part) == KAOS_LIMIT);
		CHECK(o.refs == obj::ref_limit_of<HostKernel::World>());
		o.refs = refs;
		b.close(h, false);
		CHECK(b.all_back());
	});
}

// An object of frames that were there before it (the boot image): whole, sealed, its pages the
// very frames, and theirs again to give back. And a page made before the object has a name.
KAOS_HOST_TEST(vm, made_of_frames, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 1);
	m.on_core(0, [&] {
		constexpr uint64_t kPages = 700;
		static mem::Pfn frames[kPages];
		for (mem::Pfn& p : frames) {
			p = F::alloc(true);
			REQUIRE(p != mem::kNoPfn);
		}
		core::vm::ObjRef r{};
		REQUIRE(Vm::create_of(
		            kPages, b.k.koids[0], [&](uint64_t i) { return frames[i]; }, r) ==
		        obj::Status::ok);
		core::vm::MemorySlot& o = Vm::at(r);
		CHECK(Vm::filled(o) && Vm::abi_flags(o) == (KAOS_MEM_EAGER | KAOS_MEM_SEALED));
		for (uint64_t i = 0; i < kPages; i += 233) {
			CHECK(Vm::page_at(o, i) == frames[i]);
		}
		Vm::abandon(r);
		b.k.reclaim_all();

		REQUIRE(Vm::create(0, 4, 0, 4, b.k.koids[0], r) == obj::Status::ok);
		const mem::Pfn p = Vm::make_page(Vm::at(r), 2);
		CHECK(p != mem::kNoPfn && Vm::make_page(Vm::at(r), 2) == p);
		CHECK(Vm::at(r).resident == 1);
		Vm::abandon(r);
		CHECK(b.all_back());
	});
}

// Each allocation of a seal refused in turn, and of a mapping of what is sealed.
KAOS_HOST_TEST(vm, seal_out_of_memory, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 2);
	m.on_core(0, [&] {
		uint32_t backing = 0, filling = 0, mapping = 0;
		for (long n = 0; n < 120; n++) {
			uint64_t h = 0, va = 0, again = 0;
			REQUIRE(b.create(b.index(0), 90, 0, 0, h) == KAOS_OK);
			REQUIRE(b.map(1, h, 0, 90, 0x40000000 + uint64_t(n) * 0x40000000, true, RW, va) ==
			        KAOS_OK);
			MemorySlot& o = core::vm::memory_of(b.named(h));
			b.k.refuse_after = n;
			const uint32_t s = b.seal(h);
			const bool sealed = (o.mflags & core::vm::kMemSealed) != 0;
			const uint32_t s2 =
			    s == KAOS_OK ? b.map(1, h, 0, 90, 0x3000000000, true, R, again) : uint32_t{KAOS_OK};
			b.k.refuse_after = -1;
			CHECK(s == KAOS_OK || s == KAOS_NO_MEMORY);
			CHECK(o.op == core::vm::Op::None);
			if (s2 != KAOS_OK) {
				CHECK(s2 == KAOS_NO_MEMORY && b.domain(1).map_count == 1);
				mapping++;
			}
			(sealed ? filling : backing) += s != KAOS_OK;
			CHECK(b.seal(h) == KAOS_OK);
			CHECK(b.domain(1).space.leaves == uint64_t{90} * b.domain(1).map_count);
			std::vector<std::set<uint64_t>> mapped(2);
			for (uint64_t p = 0; p < 90; p++) {
				mapped[1].insert({va + p * kPage, 0x3000000000 + p * kPage});
			}
			std::string why;
			CHECK(b.recount(mapped, {h}, why));
			CHECK(b.unmap(1, va, 90) == KAOS_OK);
			if (s == KAOS_OK && s2 == KAOS_OK) {
				CHECK(b.unmap(1, 0x3000000000, 90) == KAOS_OK);
			}
			b.close(h, false);
			b.k.reclaim_all();
		}
		CHECK(backing > 80 && filling > 0 && mapping > 0);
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
		bool exec, resizable;
	};
	std::vector<std::array<Page, kWindow>> want(3);
	std::vector<Object> objects;
	std::set<uint64_t> alive;
	uint64_t next_id = 1;
	std::map<std::string, uint32_t> did;
	const auto live_page = [&](const Page& p) { return alive.contains(p.object); };
	// A resize or a seal that is under way while the other calls go on.
	struct Pending {
		uint64_t id = 0; // the object, 0: none
		uint64_t h = 0, gen = 0, was = 0, to = 0;
		uint32_t index = 0;
		bool seal = false;
	} op;
	const auto caller = std::make_unique<ThreadSlot>();
	std::set<uint64_t> sealed;
	// Pages stored to, by object and page: 1 its mark is there, 2 it may be a new page.
	std::map<std::pair<uint64_t, uint64_t>, int> stored;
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
			if (op.id != 0 && rng() % 2 == 0) { // one more step
				Pinned p = b.pinned(op.h);
				uint64_t old = 0;
				uint32_t s = KAOS_REVOKED;
				if (p.obj != nullptr && rng() % 40 != 0) {
					MemorySlot& o = core::vm::memory_of(*p.obj);
					s = op.seal ? Vm::seal(o, true) : Vm::resize(o, op.to, true, old);
				}
				if (s == KAOS_REVOKED) { // its handle is gone, or its thread was killed
					Vm::step_abandon(*caller);
					if (!op.seal) {
						sizes[op.id] = op.was;
						for (auto& [where, state] : stored) {
							if (where.first == op.id && where.second >= op.to) {
								state = 2;
							}
						}
					}
					did["abandoned"]++;
					op = {};
				} else if (s != core::vm::kAgain) {
					CHECK(s == KAOS_OK);
					if (op.seal) {
						sealed.insert(op.id);
						did["seal"]++;
					} else {
						std::erase_if(stored, [&](const auto& e) {
							return e.first.first == op.id && e.first.second >= op.to;
						});
						did["shrink"]++;
					}
					op = {};
				}
			}
			switch (rng() % 14) {
			case 12:
			case 13: { // resize or seal
				if (objects.empty()) {
					break;
				}
				const Object& o = objects[rng() % objects.size()];
				const bool seal = rng() % 8 == 0;
				const uint64_t to = rng() % (o.max + 2);
				MemorySlot& slot = core::vm::memory_of(b.named(o.h));
				const bool is_sealed = (slot.mflags & core::vm::kMemSealed) != 0;
				uint64_t old = 0;
				const uint32_t s = seal ? Vm::seal(slot, false) : Vm::resize(slot, to, false, old);
				const bool may = seal ? !o.exec : o.resizable && !is_sealed;
				const uint32_t expect = !may                            ? KAOS_INVALID
				                        : !seal && to > o.max           ? KAOS_OUT_OF_RANGE
				                        : seal && sealed.contains(o.id) ? KAOS_OK
				                        : op.id == o.id                 ? KAOS_BUSY
				                        : !seal && to >= sizes[o.id]    ? KAOS_OK
				                                                        : core::vm::kAgain;
				// Sealed by a call that did not fill every mapping: this one may have it done at
				// once.
				const bool finished = seal && s == KAOS_OK && is_sealed;
				CHECK(s == expect || finished);
				if (finished) {
					sealed.insert(o.id);
				}
				if (s == KAOS_OK && !seal) {
					CHECK(old == sizes[o.id]);
					sizes[o.id] = to;
					did["grow"]++;
				} else if (s == core::vm::kAgain) {
					caller->step_kind = core::sched::StepKind::Operate;
					caller->step_index = Threads::index_of(slot.header);
					caller->step_gen = obj::generation(slot.header.state);
					if (op.id != 0) { // one caller here: to the end at once
						uint32_t s1;
						while ((s1 = seal ? Vm::seal(slot, true)
						                  : Vm::resize(slot, to, true, old)) == core::vm::kAgain) {
						}
						CHECK(s1 == KAOS_OK);
						if (seal) {
							sealed.insert(o.id);
						} else {
							sizes[o.id] = to;
							std::erase_if(stored, [&](const auto& e) {
								return e.first.first == o.id && e.first.second >= to;
							});
						}
						caller->step_index = op.index;
						caller->step_gen = op.gen;
						break;
					}
					op = {.id = o.id,
					      .h = o.h,
					      .gen = caller->step_gen,
					      .was = sizes[o.id],
					      .to = to,
					      .index = caller->step_index,
					      .seal = seal};
					if (!seal) {
						sizes[o.id] = to; // a touch above it is Bus from now on
					}
				}
				break;
			}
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
				o.resizable = (flags & KAOS_MEM_RESIZABLE) != 0;
				o.max = o.resizable ? o.size + rng() % 20 : o.size;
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
					const auto was = stored.find({p.object, p.page});
					const int state = was == stored.end() ? 0 : was->second;
					CHECK_MSG(state == 1   ? *word == mark
					          : state == 0 ? *word == 0
					                       : *word == 0 || *word == mark,
					          "a page has contents that are not its own");
					*word = mark;
					stored[{p.object, p.page}] = 1;
					did["touch"]++;
				}
			}
			}
			if (n % 16 == 0) {
				b.k.reclaim_all();
				for (uint32_t i = 0; i < 3; i++) { // K.51
					for (uint64_t v = 0; v < kWindow; v++) {
						const Page& p = want[i][v];
						if (sealed.contains(p.object) && p.page < sizes[p.object]) {
							CHECK_MSG(
							    sv::translate(b.domain(i).space, b.k.phys, kBase + v * kPage).ok,
							    "a sealed page would fault");
						}
					}
				}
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
		for (const char* what : {"create", "close", "map", "unmap", "protect", "touch", "recount",
		                         "grow", "shrink", "seal", "abandoned"}) {
			CHECK_MSG(did[what] > 30, what);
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
// §4.15: a program that maps and unmaps for ever has no more tables than it needs at once, for
// what is free again is given again: the tables that an unmapping leaves are kept.
KAOS_HOST_TEST(vm, tables_used_again, MachineBuilder::qemu_virt().cores(1))
{
	Bench b(m, 1);
	m.on_core(0, [&] {
		constexpr uint64_t kPages = 272; // a thread's stack
		uint64_t h = 0, va[4]{};
		REQUIRE(b.create(0, kPages, 0, 0, h) == KAOS_OK);
		uint64_t tables = 0;
		for (uint32_t i = 0; i < 2000; i++) {
			uint64_t& at = va[i * 7 % 4]; // the oldest goes, and never the one before the gap
			if (at != 0) {
				CHECK(b.unmap(0, at, kPages) == KAOS_OK);
			}
			CHECK(b.map(0, h, 0, kPages, 0, false, R, at) == KAOS_OK);
			(void)Vm::fault(b.domain(0), at, Access::Read);
			(void)Vm::fault(b.domain(0), at + (kPages - 1) * kPage, Access::Read);
			if (i == 8) {
				tables = b.domain(0).space.tables;
			}
		}
		CHECK_MSG(b.domain(0).space.tables <= tables + 2, "mappings in turn leave tables behind");
		for (const uint64_t at : va) {
			CHECK(b.unmap(0, at, kPages) == KAOS_OK);
		}
		b.close(h, false);
		CHECK(b.all_back(false));
	});
}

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

// §4.4, §4.6, §4.7 step 6: runs, reaches and attributes: where the frames are, what an object's
// mappings say, what the kernel then refuses, and every frame back, whatever was refused memory.
KAOS_HOST_TEST(vm, runs_and_attributes, MachineBuilder::qemu_virt().cores(1))
{
	constexpr uint64_t kRun = KAOS_MEM_CONTIGUOUS, kUc = KAOS_MEM_ATTR_UNCACHED,
	                   kWc = KAOS_MEM_ATTR_WRITE_COMBINE;
	Bench b(m, 1);
	b.k.svpbmt = true;
	m.on_core(0, [&] {
		uint64_t next = 0x4000'0000;
		const struct {
			uint64_t pages, flags, align;
			uint32_t blocks; // that leave the direct map one by one
		} shapes[] = {
		    {1, kRun, 0, 0},          {5, kRun, 4, 0},          {300, kRun, 0, 0},
		    {512, kRun, 9, 0},        {7, kRun | kUc, 3, 0},    {512, kRun | kWc, 0, 0},
		    {1100, kRun | kWc, 0, 3}, {600, kRun | kUc, 11, 2}, {40, KAOS_MEM_EAGER | kUc, 0, 0},
		    {40, kWc, 0, 0}};
		for (const auto& s : shapes) {
			uint64_t h = 0, va = 0;
			const uint32_t before = b.k.converted;
			REQUIRE(Vm::check_create(s.pages, s.flags, s.align) == KAOS_OK);
			REQUIRE(b.create(b.index(0), s.pages, s.flags, s.align, h) == KAOS_OK);
			CHECK(b.k.converted - before == s.blocks);
			MemorySlot& o = core::vm::memory_of(b.named(h));
			CHECK(Vm::abi_flags(o) == s.flags && o.contig_left == 0);
			CHECK(b.map(0, h, 0, s.pages, next, true, RW, va) == KAOS_OK);
			const auto attr = sv::Attr((s.flags & KAOS_MEM_ATTR_MASK) >> KAOS_MEM_ATTR_SHIFT);
			uint64_t first = 0;
			std::set<uint64_t> mapped;
			for (uint64_t i = 0; i < s.pages; i++) {
				REQUIRE(Vm::fault(b.domain(0), va + i * kPage, Access::Write) == Fault::Resolved);
				const sv::Translation t =
				    sv::translate(b.domain(0).space, b.k.phys, va + i * kPage);
				first = i == 0 ? t.pa : first;
				CHECK(t.ok && (t.pte & sv::PTE_PBMT_MASK) ==
				                  (sv::encode(RW, attr, true, true).bits & sv::PTE_PBMT_MASK));
				if ((s.flags & kRun) != 0) {
					CHECK_MSG(t.pa == first + i * kPage, "a run with a gap");
				}
				CHECK(b.k.uncached(mem::pfn_of(t.pa)) == (attr != sv::Attr::Cached));
				mapped.insert(va + i * kPage);
			}
			CHECK(first % (kPage << s.align) == 0);
			std::string why;
			CHECK_MSG(b.recount({mapped}, {h}, why), why.c_str());
			// What reads or writes a page by the kernel's own address.
			uint64_t word = 0;
			CHECK(Vm::words(b.domain(0), va, &word, 1, false) ==
			      (attr == sv::Attr::Cached ? KAOS_OK : KAOS_NO_RIGHTS));
			mem::Pfn p = 0;
			const uint32_t held = Vm::hold_page(o, 0, p);
			CHECK((held == KAOS_OK) == (attr == sv::Attr::Cached && (s.flags & kRun) != 0));
			if (held == KAOS_OK) {
				Vm::drop_page(p);
			}
			uint64_t part = 0;
			CHECK(b.seal(h) == KAOS_OK && b.slice(b.index(0), h, 0, 1, part) == KAOS_OK);
			CHECK(core::vm::memory_of(b.named(part)).attr == uint8_t(attr));
			CHECK(b.unmap(0, va, s.pages) == KAOS_OK);
			b.close(part, false);
			b.close(h, false);
			b.k.reclaim_all();
			next += 0x100'0000;
		}
		// A reach: every page inside it, whichever way the object gets them.
		mem::Within reach{};
		const host::Bank& ram = m.config().ram.front();
		reach.add(ram.base + (32 << 20), ram.base + (48 << 20) - 1);
		for (const uint64_t flags : {uint64_t{0}, uint64_t{KAOS_MEM_EAGER}, kRun, kRun | kUc}) {
			core::vm::ObjRef r{};
			REQUIRE(Vm::create(b.index(0), 20, flags | KAOS_MEM_WITHIN_REACH, 0, b.k.koids[0], r,
			                   {}, reach) == Status::ok);
			while (!Vm::filled(Vm::at(r))) {
				REQUIRE(Vm::fill_step(Vm::at(r)));
			}
			for (uint64_t i = 0; i < 20; i++) {
				const mem::Pfn p = Vm::make_page(Vm::at(r), i);
				CHECK_MSG(p != mem::kNoPfn && reach.holds(p, p + 1), "a page out of reach");
			}
			CHECK(Vm::abi_flags(Vm::at(r)) == (flags | KAOS_MEM_WITHIN_REACH));
			Vm::abandon(r);
			b.k.reclaim_all();
		}
		// Refused at every allocation of a run's making: the rest of the run goes back.
		uint32_t refused = 0;
		const uint64_t used = b.domain(0).frames_used;
		for (long n = 0; n < 12; n++) {
			b.k.refuse_after = n;
			uint64_t h = 0;
			refused += b.create(b.index(0), 1100, kRun | kUc, 0, h) != KAOS_OK;
			b.k.refuse_after = -1;
			if (h != 0) {
				b.close(h, false);
			}
			b.k.reclaim_all();
			CHECK(b.domain(0).frames_used == used);
		}
		CHECK(refused > 3 && refused < 12);
		CHECK_MSG(b.all_back(), "a refused run left frames");
	});
}
