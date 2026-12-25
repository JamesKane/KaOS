// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Call dispatch (LLD-02.1 §4.1, §4.2): from the frame of a thread's ecall to its answer. The number
// first, then handles, rights and authorities, the other arguments, resources (§2.3). A number or
// an operation that is not built yet is UNSUPPORTED and changes nothing.
//
// `P` is the scheduler's platform with the user copies, which reach the running thread's space.
// A copy out has no effect before it that would need undoing: only calls that change nothing else
// write to user memory.
//
// A call that goes by steps (mem_create with EAGER, vm_map of sealed memory, vm_unmap, vm_protect,
// mem's RESIZE and SEAL) puts the pc back on its ecall between them, with its arguments as they
// were (§4.6): the thread can be preempted or killed there. What it has done is in its slot
// (step_*).
#pragma once

#include "debug/debug.hpp"
#include "enter.hpp"
#include "hw/lease.hpp"
#include "ipc/fault.hpp"
#include "ipc/ipc.hpp"
#include "ipc/paging.hpp"
#include "sched/scheduler.hpp"
#include "vm/vm.hpp"
#include "wait/addr.hpp"
#include "wait/doorbell.hpp"
#include "wait/wait.hpp"

#include <array>
#include <kaos/abi/calls.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/version.h>

namespace kaos::core {

namespace obj = kaos::object;

template <class P>
concept CallPlatform =
    sched::SchedPlatform<P> && vm::VmPlatform<P> && ipc::IpcPlatform<P> && wait::AddrPlatform<P> &&
    hw::HwPlatform<P> && requires(uint32_t core, void* k, const void* ck, uint64_t va) {
	    { P::copy_in(k, va, uint64_t{}) } -> std::same_as<bool>;   // false: BAD_ADDRESS
	    { P::copy_out(va, ck, uint64_t{}) } -> std::same_as<bool>; // false: BAD_ADDRESS
	    { P::koids(core) } -> std::same_as<kaos::object::KoidBlock&>;
	    // log_write's: n <= KAOS_LOG_WRITE_MAX user bytes, all of them or none.
	    { P::log_write(va, uint64_t{}) } -> std::same_as<uint32_t>;
    };

// The calls whose first argument is an operation word (§4.2).
constexpr bool has_operation(uint64_t number)
{
	return (number >= KAOS_SYS_LEASE && number <= KAOS_SYS_SIGNAL_CTL) ||
	       number == KAOS_SYS_THREAD_CTL;
}

// The host tests' control.
#ifdef KAOS_CALLS_FLAW_KEEPS_AUTHORITIES
inline constexpr bool kFlawKeepsAuthorities = true;
#else
inline constexpr bool kFlawKeepsAuthorities = false;
#endif

#ifdef KAOS_CALLS_FLAW_NEVER_HELPS
inline constexpr bool kFlawNeverHelps = true;
#else
inline constexpr bool kFlawNeverHelps = false;
#endif

// So many dead objects may wait on a core's reclaim queue before who makes or closes more there
// has to help (LLD-02.3 §4.7): few beside the slots that an arena has for each core.
inline constexpr uint32_t kReclaimBacklog = 64;

template <CallPlatform P> class Calls
{
  public:
	using ThreadSlot = sched::ThreadSlot;

	static void dispatch(uint32_t core, ThreadSlot& t, crucible::Frame& f)
	{
		const uint64_t number = crucible::frame_call_number(f);
		const Args a{crucible::frame_arg(f, 0), crucible::frame_arg(f, 1),
		             crucible::frame_arg(f, 2), crucible::frame_arg(f, 3),
		             crucible::frame_arg(f, 4), crucible::frame_arg(f, 5)};
		if (number == KAOS_SYS_THREAD_EXIT) { // no answer: it does not return
			Sched::exit_self(t, int64_t(a.a0));
			return;
		}
		if (Ipc::is_call(number)) {
			Ipc::enter(core, t, f);
			return;
		}
		if (must_help(core, t, number)) {
			(void)k().reclaim_run_one(core); // one step an entry, on its own time
			crucible::frame_rewind_call(f);
			return;
		}
		const Result r = call(core, t, number, a);
		if (r.status == vm::kAgain) {
			crucible::frame_rewind_call(f);
			return;
		}
		if (r.status == wait::kWaits) { // its waker answers, or has it make the call again
			Sched::block(core, t);
			return;
		}
		if (t.step_kind != StepKind::None) { // refused before its last step
			Hw::step_abandon(t);
		}
		t.step_cursor = 0;
		if (r.status == KAOS_BAD_ADDRESS && ipc::Paging<P>::retry_call(core, t, f)) {
			return;
		}
		answer(f, r.status, r.r1, r.r2, r.r3, r.r4);
		if constexpr (requires { P::answered(number, a.a0, f); }) {
			P::answered(number, a.a0, f);
		}
		// The answer is in the frame before anything can save or resume it.
		if (number == KAOS_SYS_SCHED && a.a0 == KAOS_SCHED_OP_YIELD) {
			Sched::end_run(core, t, sched::EndWhy::Yield);
		}
	}

  private:
	using Threads = sched::Threads<P>;
	using Sched = sched::Scheduler<P>;
	using Vm = vm::Vm<P>;
	using Wait = wait::Wait<P>;
	using AddrWait = wait::AddrWait<P>;
	using Doorbell = wait::Doorbell<P>;
	using Ipc = ipc::Ipc<P>;
	using Hw = hw::Hw<P>;
	using Supply = hw::Supply<P, sched::Scheduler<P>>;
	using Debug = debug::Debug<P>;
	using SchedContextSlot = sched::SchedContextSlot;
	using W = typename P::W;
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Pinned = typename Kernel::Pinned;
	using Kind = obj::Kind;
	using StepKind = sched::StepKind;
	using Status = obj::Status;
	using Guard = obj::TicketGuard<W>;

	struct Args {
		uint64_t a0, a1, a2, a3, a4, a5;
	};
	struct Result {
		uint32_t status = KAOS_OK;
		uint64_t r1 = 0, r2 = 0, r3 = 0, r4 = 0;
		// NOLINTBEGIN(google-explicit-constructor): a call returns its status
		constexpr Result(uint32_t s, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0, uint64_t d = 0)
		    : status(s), r1(a), r2(b), r3(c), r4(d)
		{
		}
		constexpr Result(Status s) : status(uint32_t(s)) {}
		// NOLINTEND(google-explicit-constructor)
	};

	static constexpr uint32_t kDomainRights = uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_KILL;
	static constexpr uint64_t kAuthorities = uint32_t(~KAOS_AUTH_RESERVED);
	static constexpr uint32_t kThreadRights = KAOS_RIGHTS_COMMON | KAOS_RIGHT_START;
	static constexpr uint32_t kEndpointRights =
	    uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_CALL | KAOS_RIGHT_REPLY;
	static constexpr uint32_t kSignalRights =
	    uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_RAISE | KAOS_RIGHT_WAIT;
	static constexpr uint32_t kSetRights =
	    uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_WATCH | KAOS_RIGHT_WAIT;
	static constexpr uint32_t kContextRights =
	    uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_BIND | KAOS_RIGHT_CONFIGURE;

	static Kernel& k() { return P::objects(); }
	static object::DomainSlot& domain(ThreadSlot& t) { return Threads::domain_at(t.domain); }
	static obj::CapTable& table(ThreadSlot& t) { return domain(t).table; }
	static bool has(ThreadSlot& t, uint32_t authority)
	{
		return (domain(t).authorities & authority) != 0;
	}
	static Status find(ThreadSlot& t, uint64_t h, Kind kind, uint32_t rights, Pinned& out)
	{
		return k().lookup(table(t), h, uint8_t(kind), rights, out);
	}
	// Every structure of the ABI is 8-aligned (§4.1).
	template <class T> static bool read(uint64_t va, T& out)
	{
		return va % 8 == 0 && P::copy_in(&out, va, sizeof(T));
	}
	template <class T> static bool write(uint64_t va, const T& in)
	{
		return va % 8 == 0 && P::copy_out(va, &in, sizeof(T));
	}

	// The reclaim thread has a budget, so whoever makes and closes objects faster than that would
	// use up the slots of all. Only a thread that would let the reclaim thread go first does.
	static bool must_help(uint32_t core, const ThreadSlot& t, uint64_t number)
	{
		switch (number) {
		case KAOS_SYS_CAP_CLOSE:
		case KAOS_SYS_MEM_CREATE:
		case KAOS_SYS_SCHED_CREATE:
		case KAOS_SYS_ENDPOINT_CREATE:
		case KAOS_SYS_BADGE_MINT:
		case KAOS_SYS_THREAD_CREATE:
		case KAOS_SYS_DOMAIN_CREATE:
		case KAOS_SYS_SIGNAL_CREATE:
		case KAOS_SYS_WAITSET_CREATE:
			return !kFlawNeverHelps && t.step_kind == StepKind::None &&
			       t.eff_prio < sched::kReclaimPrio && k().reclaim_count(core) > kReclaimBacklog;
		default:
			return false;
		}
	}

	static Result call(uint32_t core, ThreadSlot& t, uint64_t number, const Args& a)
	{
		switch (number) {
		case KAOS_SYS_CAP_CLOSE:
			return cap_close(t, a);
		case KAOS_SYS_CAP_ATTENUATE:
			return cap_attenuate(t, a);
		case KAOS_SYS_CAP_COPY:
			return cap_copy(t, a);
		case KAOS_SYS_CAP_INFO:
			return cap_info(t, a);
		case KAOS_SYS_MEM_CREATE:
			return mem_create(core, t, a);
		case KAOS_SYS_VM_MAP:
			return vm_map(t, a);
		case KAOS_SYS_VM_UNMAP:
			return vm_unmap(t, a);
		case KAOS_SYS_VM_PROTECT:
			return vm_protect(t, a);
		case KAOS_SYS_SCHED_CREATE:
			return sched_create(core, t, a);
		case KAOS_SYS_ENDPOINT_CREATE:
			return endpoint_create(core, t, a);
		case KAOS_SYS_BADGE_MINT:
			return badge_mint(core, t, a);
		case KAOS_SYS_BADGE_REVOKE:
			return badge_revoke(t, a);
		case KAOS_SYS_THREAD_CREATE:
			return thread_create(t, a);
		case KAOS_SYS_THREAD_START:
			return thread_start(t, a);
		case KAOS_SYS_THREAD_INFO:
			return thread_info(t, a);
		case KAOS_SYS_DOMAIN_CREATE:
			return domain_create(core, t, a);
		case KAOS_SYS_DOMAIN_KILL:
			return domain_kill(t, a);
		case KAOS_SYS_DOMAIN_INFO:
			return domain_info(t, a);
		case KAOS_SYS_FAULT_BIND:
			return fault_bind(t, a);
		case KAOS_SYS_DEBUG:
			return debug_ctl(t, a);
		case KAOS_SYS_ADDR_WAIT:
			return addr_wait(t, a);
		case KAOS_SYS_ADDR_WAKE:
			return addr_wake(t, a);
		case KAOS_SYS_SIGNAL_CREATE:
			return signal_create(core, t, a);
		case KAOS_SYS_SIGNAL_RAISE:
			return signal_raise(t, a);
		case KAOS_SYS_SIGNAL_WAIT:
			return signal_wait(t, a);
		case KAOS_SYS_WAITSET_CREATE:
			return waitset_create(core, t);
		case KAOS_SYS_WAITSET_WATCH:
			return waitset_watch(core, t, a);
		case KAOS_SYS_WAITSET_WAIT:
			return waitset_wait(t, a);
		case KAOS_SYS_LOG_WRITE:
			return log_write(t, a);
		case KAOS_SYS_SCHED:
			return sched_ctl(t, a);
		case KAOS_SYS_DOORBELL:
			return doorbell_ctl(core, t, a);
		case KAOS_SYS_THREAD_CTL:
			return thread_ctl(t, a);
		case KAOS_SYS_MEM:
			return mem_ctl(core, t, a);
		case KAOS_SYS_LEASE:
			return lease_ctl(core, t, a);
		case KAOS_SYS_SUPPLY:
			return supply_ctl(core, t, a);
		default:
			return KAOS_UNSUPPORTED;
		}
	}

	// ---- Handles (LLD-02.3 §4.9) -------------------------------------------------------------

	static Result cap_close(ThreadSlot& t, const Args& a)
	{
		if ((a.a1 & ~uint64_t{KAOS_CAP_CLOSE_DESTROY}) != 0) {
			return bad_argument(t, a.a0);
		}
		return k().cap_close(table(t), a.a0, a.a1 != 0);
	}
	static Result cap_attenuate(ThreadSlot& t, const Args& a)
	{
		if (!rights_word(a.a1)) {
			return bad_argument(t, a.a0);
		}
		return k().cap_attenuate(table(t), a.a0, uint32_t(a.a1));
	}
	static Result cap_copy(ThreadSlot& t, const Args& a)
	{
		if (!rights_word(a.a1)) {
			return bad_argument(t, a.a0);
		}
		uint64_t h = 0;
		const Status s = k().cap_copy(table(t), a.a0, uint32_t(a.a1), a.a2, h);
		return {uint32_t(s), h};
	}
	// Works without INSPECT, and on a dead object: what the handle itself says.
	static Result cap_info(ThreadSlot& t, const Args& a)
	{
		obj::Resolved r{};
		if (const Status s = obj::resolve<W>(table(t), a.a0, 0, 0, r); s != Status::ok) {
			return s;
		}
		if (a.a1 != 0) {
			kaos_cap_info i{};
			i.koid = r.koid;
			i.rights = r.rights;
			i.kind = r.kind;
			Pinned p;
			if (r.kind == uint8_t(Kind::domain) &&
			    find(t, a.a0, Kind::domain, KAOS_RIGHT_INSPECT, p) == Status::ok) {
				i.aux0 = uint64_t(object::life_of(object::domain_of(*p.obj)));
			} else if (r.kind == uint8_t(Kind::memory) &&
			           find(t, a.a0, Kind::memory, KAOS_RIGHT_INSPECT, p) == Status::ok) {
				vm::MemorySlot& m = vm::memory_of(*p.obj);
				const Guard g(&m.header.lock, obj::kRankObject);
				i.aux0 = m.size;
				i.aux1 = Vm::abi_flags(m);
			} else if (r.kind == uint8_t(Kind::lease) &&
			           find(t, a.a0, Kind::lease, KAOS_RIGHT_INSPECT, p) == Status::ok) {
				i.aux0 = Hw::abi_state(hw::lease_of(*p.obj));
			} else if (r.kind == uint8_t(Kind::stream) &&
			           find(t, a.a0, Kind::stream, KAOS_RIGHT_INSPECT, p) == Status::ok) {
				i.aux1 = Hw::stream_aux(hw::stream_of(*p.obj));
			} else if (r.kind == uint8_t(Kind::doorbell) &&
			           find(t, a.a0, Kind::doorbell, KAOS_RIGHT_INSPECT, p) == Status::ok) {
				i.aux0 = Doorbell::state_of(*p.obj);
			} else if (r.kind == uint8_t(Kind::badge) &&
			           find(t, a.a0, Kind::badge, 0, p) == Status::ok) {
				// Numbers that grant nothing: is this the same as another, or one of my own?
				i.aux0 = ipc::badge_of(*p.obj).ep_koid;
				i.aux1 = ipc::badge_of(*p.obj).value;
			}
			if (!write(a.a1, i)) {
				return KAOS_BAD_ADDRESS;
			}
		}
		return {KAOS_OK, r.kind, r.rights, r.koid};
	}
	static constexpr bool rights_word(uint64_t rights)
	{
		return rights >> 32 == 0 && (rights & KAOS_RIGHTS_RESERVED) == 0;
	}
	// INVALID, unless the handle is wrong already.
	static Result bad_argument(ThreadSlot& t, uint64_t h)
	{
		obj::Resolved r{};
		const Status s = obj::resolve<W>(table(t), h, 0, 0, r);
		return s != Status::ok ? s : Status::invalid;
	}

	// ---- Memory (LLD-02.4 §4.7, §4.15) -------------------------------------------------------

	static Result mem_create(uint32_t core, ThreadSlot& t, const Args& a)
	{
		if ((a.a1 & KAOS_MEM_EXEC) != 0 && !has(t, KAOS_AUTH_MINT_EXEC)) {
			return KAOS_NO_RIGHTS;
		}
		vm::ObjRef pager{};
		if ((a.a1 & KAOS_MEM_PAGED) != 0) {
			obj::Resolved r{};
			if (const Status s = Ipc::find_callable(t, a.a3, r); s != Status::ok) {
				return s;
			}
			pager = {r.index, r.kind, {}, r.gen};
		}
		mem::Within within{};
		if ((a.a1 & KAOS_MEM_WITHIN_REACH) != 0 ||
		    ((a.a1 & KAOS_MEM_CONTIGUOUS) != 0 && a.a3 != 0)) {
			Pinned s;
			if (const Status e = find(t, a.a3, Kind::stream, 0, s); e != Status::ok) {
				return e;
			}
			within = hw::within_of(hw::stream_of(*s.obj).reach);
		}
		if (const uint32_t s = Vm::check_create(a.a0, a.a1, a.a2); s != KAOS_OK) {
			return s;
		}
		vm::ObjRef r{t.step_index, uint8_t(Kind::memory), {}, t.step_gen};
		if (t.step_kind == StepKind::None) {
			if (const Status s =
			        Vm::create(t.domain, a.a0, a.a1, a.a2, P::koids(core), r, pager, within);
			    s != Status::ok) {
				return s;
			}
		}
		vm::MemorySlot& m = Vm::at(r);
		if (!Vm::filled(m)) {
			begin_step(t, StepKind::Create, r.index, r.gen); // dispatch abandons it if this fails
			if (!Vm::fill_step(m)) {
				return KAOS_NO_MEMORY;
			}
			if (!Vm::filled(m)) {
				return vm::kAgain;
			}
		}
		t.step_kind = StepKind::None;
		uint64_t h = 0;
		const Status s = k().install(table(t), m.header, r.gen, Vm::rights_of(a.a1), false, h);
		if (s != Status::ok) {
			Vm::abandon(r);
		}
		return {uint32_t(s), h};
	}
	static Result vm_map(ThreadSlot& t, const Args& a)
	{
		Pinned d, m;
		if (const Status s = find(t, a.a0, Kind::domain, KAOS_RIGHT_MANAGE, d); s != Status::ok) {
			return s;
		}
		if (t.step_kind != StepKind::MapUndo) {
			Status s = find(t, a.a1, Kind::memory, 0, m);
			if (s == Status::bad_handle) {
				s = find(t, a.a1, Kind::window, 0, m);
			}
			if (s != Status::ok && t.step_kind == StepKind::MapFill) { // gone since the last step
				t.step_kind = StepKind::MapUndo;
				t.step_cursor = uint64_t(s);
				return vm::kAgain;
			}
			if (s != Status::ok) {
				return s;
			}
		}
		const uint64_t prot = a.a5 & ~uint64_t{KAOS_MAP_FIXED};
		// The rights before the other arguments, W+X among them.
		if (m.obj != nullptr) {
			if (m.kind == uint8_t(Kind::window) && (prot & KAOS_PROT_EXEC) != 0) {
				return KAOS_INVALID; // no handle of one has the right
			}
			if ((prot & ~uint64_t{Vm::prot_of_rights(m.rights)} & 7) != 0) {
				return KAOS_NO_RIGHTS;
			}
			if (!Vm::prot_ok(prot)) {
				return KAOS_INVALID;
			}
		}
		object::DomainSlot& into = object::domain_of(*d.obj);
		if (t.step_kind == StepKind::None) {
			uint64_t va = 0;
			bool prefill = false;
			const uint32_t s = Vm::map(into, m, a.a2, a.a3, a.a4, (a.a5 & KAOS_MAP_FIXED) != 0,
			                           uint8_t(prot), va, prefill);
			if (s != KAOS_OK || !prefill) {
				return {s, va};
			}
			begin_step(t, StepKind::MapFill, 0, va);
			t.step_cursor = va;
		}
		// Sealed: a touch must never want for a page, nor for a table to put it in (K.51).
		const uint64_t va = t.step_gen;
		if (t.step_kind == StepKind::MapFill) {
			const uint32_t s = Vm::map_fill(into, m, t.step_cursor, va + a.a3 * mem::kPageSize);
			if (s == KAOS_OK) {
				t.step_kind = StepKind::None;
				return {s, va};
			}
			if (s != vm::kAgain) {
				t.step_kind = StepKind::MapUndo;
				t.step_cursor = s;
			}
			return vm::kAgain;
		}
		if (Vm::unmap(into, va, a.a3, true) == vm::kAgain) {
			return vm::kAgain;
		}
		t.step_kind = StepKind::None;
		return uint32_t(t.step_cursor); // why it could not be filled
	}
	static void begin_step(ThreadSlot& t, StepKind kind, uint32_t index, uint64_t gen)
	{
		t.step_kind = kind;
		t.step_index = index;
		t.step_gen = gen;
	}
	// LLD-02.4 §4.19. The answer is given before the entries are seen to: if it cannot be, the
	// marks are as they were, and the call may be made again.
	static Result mem_scan(ThreadSlot& t, const Args& a, vm::MemorySlot& m, uint32_t index,
	                       uint64_t gen, bool mine)
	{
		constexpr uint64_t kKinds = uint64_t{KAOS_MEM_SCAN_ACCESSED} | KAOS_MEM_SCAN_DIRTY;
		uint32_t s = KAOS_OK;
		if (!mine) {
			if ((a.a4 & kKinds) == 0 || (a.a4 & ~(kKinds | KAOS_MEM_SCAN_CLEAR)) != 0 ||
			    a.a3 == 0 || a.a3 > KAOS_MEM_SCAN_MAX || a.a5 % 8 != 0) {
				return KAOS_INVALID;
			}
			uint64_t bits[2 * Vm::kScanWords]{};
			uint64_t* const accessed = bits;
			uint64_t* const dirty = bits + Vm::kScanWords;
			s = Vm::scan(m, a.a2, a.a3, a.a4, accessed, dirty);
			if (s != KAOS_OK && s != vm::kAgain) {
				return s;
			}
			// One bit a page for each kind that was asked for, ACCESSED first, each in whole words.
			const uint64_t words = (a.a3 + 63) / 64;
			const bool both = (a.a4 & kKinds) == kKinds;
			const uint64_t* const first = (a.a4 & KAOS_MEM_SCAN_ACCESSED) != 0 ? accessed : dirty;
			if (!P::copy_out(a.a5, first, words * 8) ||
			    (both && !P::copy_out(a.a5 + words * 8, dirty, words * 8))) {
				Vm::scan_undo(m, a.a2, a.a3, a.a4, accessed, dirty);
				return KAOS_BAD_ADDRESS;
			}
			if (s == vm::kAgain) {
				begin_step(t, StepKind::Operate, index, gen);
			}
		}
		if (s == KAOS_OK && mine) {
			s = Vm::scan_maps(m, a.a2, a.a3, a.a4);
			if (s != vm::kAgain) {
				t.step_kind = StepKind::None;
			}
		}
		return {s, s == KAOS_OK ? a.a3 : 0, s == KAOS_OK ? Vm::refs(m) : 0};
	}
	static Result mem_discard(ThreadSlot& t, const Args& a, vm::MemorySlot& m, uint32_t index,
	                          uint64_t gen, bool mine)
	{
		uint64_t gone = mine ? t.step_cursor >> 32 : 0, kept = mine ? uint32_t(t.step_cursor) : 0;
		const uint32_t s = Vm::discard(m, a.a2, a.a3, mine, gone, kept);
		if (s == vm::kAgain) {
			begin_step(t, StepKind::Operate, index, gen);
			t.step_cursor = gone << 32 | kept;
			return s;
		}
		if (mine) {
			t.step_kind = StepKind::None;
		}
		return {s, s == KAOS_OK ? gone : 0, s == KAOS_OK ? kept : 0};
	}
	// LLD-02.1 §4.2, `mem`.
	static Result mem_ctl(uint32_t core, ThreadSlot& t, const Args& a)
	{
		switch (a.a0) {
		case KAOS_MEM_OP_RESIZE:
		case KAOS_MEM_OP_SEAL: {
			const bool seal = a.a0 == KAOS_MEM_OP_SEAL;
			Pinned p;
			if (const Status s =
			        find(t, a.a1, Kind::memory, seal ? KAOS_RIGHT_MANAGE : KAOS_RIGHT_RESIZE, p);
			    s != Status::ok) {
				return s;
			}
			vm::MemorySlot& m = vm::memory_of(*p.obj);
			const uint32_t index = k().index_of(*p.obj);
			const bool mine =
			    t.step_kind == StepKind::Operate && t.step_index == index && t.step_gen == p.gen;
			uint64_t old = 0;
			const uint32_t s = seal ? Vm::seal(m, mine) : Vm::resize(m, a.a2, mine, old);
			if (s == vm::kAgain) {
				begin_step(t, StepKind::Operate, index, p.gen);
			} else if (mine && s != KAOS_INVALID) {
				t.step_kind = StepKind::None; // it has cleared up after itself
			}
			return {s, s == KAOS_OK ? old : 0};
		}
		case KAOS_MEM_OP_SUPPLY: {
			Pinned to, from;
			if (const Status s = find(t, a.a1, Kind::memory, KAOS_RIGHT_MANAGE, to);
			    s != Status::ok) {
				return s;
			}
			if (const Status s = find(t, a.a3, Kind::memory, KAOS_RIGHT_MAP_READ, from);
			    s != Status::ok) {
				return s;
			}
			uint64_t at = uint32_t(t.step_cursor), filled = t.step_cursor >> 32;
			const uint32_t s = Vm::supply(vm::memory_of(*to.obj), a.a2, vm::memory_of(*from.obj),
			                              a.a4, a.a5, at, filled);
			t.step_cursor = filled << 32 | at;
			return {s, filled};
		}
		case KAOS_MEM_OP_SCAN:
		case KAOS_MEM_OP_DISCARD: {
			Pinned p;
			if (const Status s = find(t, a.a1, Kind::memory, KAOS_RIGHT_MANAGE, p);
			    s != Status::ok) {
				return s;
			}
			vm::MemorySlot& m = vm::memory_of(*p.obj);
			const uint32_t index = k().index_of(*p.obj);
			const bool mine =
			    t.step_kind == StepKind::Operate && t.step_index == index && t.step_gen == p.gen;
			return a.a0 == KAOS_MEM_OP_SCAN ? mem_scan(t, a, m, index, p.gen, mine)
			                                : mem_discard(t, a, m, index, p.gen, mine);
		}
		case KAOS_MEM_OP_SYNC_ICACHE: {
			Pinned d;
			if (const Status s = find(t, a.a1, Kind::domain, KAOS_RIGHT_MANAGE, d);
			    s != Status::ok) {
				return s;
			}
			return Vm::sync_range(object::domain_of(*d.obj), a.a2, a.a3);
		}
		case KAOS_MEM_OP_SLICE: {
			Pinned p;
			if (const Status s = find(t, a.a1, Kind::memory, KAOS_RIGHT_MAP_READ, p);
			    s != Status::ok) {
				return s;
			}
			if (!rights_word(a.a4)) {
				return KAOS_INVALID;
			}
			if ((a.a4 & ~uint64_t{p.rights}) != 0) {
				return KAOS_NO_RIGHTS;
			}
			vm::ObjRef r{};
			if (const uint32_t s = Vm::slice(t.domain, p, a.a2, a.a3, P::koids(core), r);
			    s != KAOS_OK) {
				return s;
			}
			uint64_t h = 0;
			const Status s =
			    k().install(table(t), Vm::at(r).header, r.gen, uint32_t(a.a4), false, h);
			if (s != Status::ok) {
				Vm::abandon(r);
			}
			return {uint32_t(s), h};
		}
		default:
			return KAOS_UNSUPPORTED;
		}
	}
	static Result vm_unmap(ThreadSlot& t, const Args& a)
	{
		Pinned d;
		if (const Status s = find(t, a.a0, Kind::domain, KAOS_RIGHT_MANAGE, d); s != Status::ok) {
			return s;
		}
		const uint32_t s = Vm::unmap(object::domain_of(*d.obj), a.a1, a.a2, t.step_cursor != 0);
		t.step_cursor = 1;
		return s;
	}
	static Result vm_protect(ThreadSlot& t, const Args& a)
	{
		Pinned d;
		if (const Status s = find(t, a.a0, Kind::domain, KAOS_RIGHT_MANAGE, d); s != Status::ok) {
			return s;
		}
		if (!Vm::prot_ok(a.a3)) {
			return KAOS_INVALID;
		}
		return Vm::protect(object::domain_of(*d.obj), a.a1, a.a2, uint8_t(a.a3), t.step_cursor);
	}

	// ---- Scheduling contexts (LLD-02.5 §4.13) ------------------------------------------------

	static Result sched_create(uint32_t core, ThreadSlot& t, const Args& a)
	{
		if (a.a0 > 0xFF || a.a1 > 0xFF) {
			return KAOS_INVALID;
		}
		kaos_sched_config c{};
		c.kind = uint8_t(a.a0);
		c.priority = uint8_t(a.a1);
		c.quantum_ns = a.a2;
		c.budget_ns = a.a3;
		c.period_ns = a.a4;
		uint64_t h = 0;
		const uint32_t s = Sched::context_create(c, has(t, KAOS_AUTH_REALTIME), t.domain,
		                                         kContextRights, table(t), P::koids(core), h);
		return {s, h};
	}
	static Result sched_ctl(ThreadSlot& t, const Args& a)
	{
		switch (a.a0) {
		case KAOS_SCHED_OP_CONFIGURE: {
			Pinned x;
			if (const Status s = find(t, a.a1, Kind::sched_context, KAOS_RIGHT_CONFIGURE, x);
			    s != Status::ok) {
				return s;
			}
			kaos_sched_config c{};
			if (!read(a.a2, c)) {
				return KAOS_BAD_ADDRESS;
			}
			return Sched::configure(sched::context_of(*x.obj), c, has(t, KAOS_AUTH_REALTIME));
		}
		case KAOS_SCHED_OP_INFO: {
			Pinned x;
			if (const Status s = find(t, a.a1, Kind::sched_context, KAOS_RIGHT_INSPECT, x);
			    s != Status::ok) {
				return s;
			}
			kaos_sched_config c{};
			const uint64_t left = Sched::info(sched::context_of(*x.obj), c);
			if (!write(a.a2, c)) {
				return KAOS_BAD_ADDRESS;
			}
			return {KAOS_OK, left};
		}
		case KAOS_SCHED_OP_BIND: {
			Pinned who, x;
			if (const Status s = find(t, a.a1, Kind::thread, KAOS_RIGHT_MANAGE, who);
			    s != Status::ok) {
				return s;
			}
			if (const Status s = find(t, a.a2, Kind::sched_context, KAOS_RIGHT_BIND, x);
			    s != Status::ok) {
				return s;
			}
			return Sched::bind(sched::thread_of(*who.obj), sched::context_of(*x.obj));
		}
		case KAOS_SCHED_OP_YIELD: // dispatch ends the run
			return KAOS_OK;
		default:
			return KAOS_UNSUPPORTED;
		}
	}

	// ---- Threads (LLD-02.5 §4.10) ------------------------------------------------------------

	static Result thread_create(ThreadSlot& t, const Args& a)
	{
		Pinned d, x;
		if (const Status s = find(t, a.a0, Kind::domain, KAOS_RIGHT_MANAGE, d); s != Status::ok) {
			return s;
		}
		kaos_thread_args n{};
		if (!read(a.a1, n)) {
			return KAOS_BAD_ADDRESS;
		}
		if (const Status s = find(t, n.sched, Kind::sched_context, KAOS_RIGHT_BIND, x);
		    s != Status::ok) {
			return s;
		}
		Pinned m;
		if (n.msg_memory != 0) {
			const Status s =
			    find(t, n.msg_memory, Kind::memory, KAOS_RIGHT_MAP_READ | KAOS_RIGHT_MAP_WRITE, m);
			if (s != Status::ok) {
				return s;
			}
		}
		if (n.flags != 0 || n.reserved0 != 0 || (n.msg_memory == 0 && n.msg_page != 0) ||
		    n.sp % 16 != 0 || n.pc % 2 != 0 || n.exit_word % 4 != 0) {
			return KAOS_INVALID;
		}
		mem::Pfn page = mem::kNoPfn;
		if (n.msg_memory != 0) {
			const uint32_t s = Vm::hold_page(vm::memory_of(*m.obj), n.msg_page, page);
			if (s != KAOS_OK) {
				return s;
			}
		}
		uint64_t h = 0, koid = 0;
		const Status s =
		    Threads::thread_create(object::domain_of(*d.obj), sched::context_of(*x.obj),
			                       {.pc = n.pc,
			                        .sp = n.sp,
			                        .tp = n.tp,
			                        .arg0 = n.arg0,
			                        .arg1 = n.arg1,
			                        .exit_word = n.exit_word,
			                        .name = n.name,
			                        .msg_pfn = page},
			                       kThreadRights, table(t), h, &koid);
		return {uint32_t(s), h, koid};
	}
	static Result endpoint_create(uint32_t core, ThreadSlot& t, const Args& a)
	{
		if (a.a0 > ipc::kQueueLimitMax) {
			return KAOS_INVALID;
		}
		uint64_t h = 0;
		const Status s =
		    Ipc::endpoint_create(core, t.domain, uint32_t(a.a0), kEndpointRights, table(t), h);
		return {uint32_t(s), h};
	}
	static Result badge_mint(uint32_t core, ThreadSlot& t, const Args& a)
	{
		Pinned e;
		if (const Status s = find(t, a.a0, Kind::endpoint, KAOS_RIGHT_MANAGE, e); s != Status::ok) {
			return s;
		}
		if (a.a1 == 0) {
			return KAOS_INVALID; // what a call by the endpoint's own handle has
		}
		uint64_t h = 0;
		const Status s =
		    Ipc::badge_mint(core, e, a.a1, KAOS_RIGHT_CALL | KAOS_RIGHT_GRANT, table(t), h);
		return {uint32_t(s), h};
	}
	static Result badge_revoke(ThreadSlot& t, const Args& a)
	{
		Pinned e;
		if (const Status s = find(t, a.a0, Kind::endpoint, KAOS_RIGHT_MANAGE, e); s != Status::ok) {
			return s;
		}
		if (a.a1 == 0) {
			return KAOS_INVALID;
		}
		if (!Ipc::badge_revoke(e, a.a1, t.step_cursor, t.step_gen)) {
			return vm::kAgain;
		}
		return {KAOS_OK, t.step_gen};
	}
	static Result thread_start(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		if (const Status s = find(t, a.a0, Kind::thread, KAOS_RIGHT_START, p); s != Status::ok) {
			return s;
		}
		return Sched::start(sched::thread_of(*p.obj));
	}
	static Result thread_info(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		if (const Status s = find(t, a.a0, Kind::thread, KAOS_RIGHT_INSPECT, p); s != Status::ok) {
			return s;
		}
		ThreadSlot& o = sched::thread_of(*p.obj);
		kaos_thread_info i{};
		i.koid = W::load(&o.header.koid, sync::Order::relaxed);
		i.domain_koid = W::load(&Threads::domain_at(o.domain).header.koid, sync::Order::relaxed);
		const sched::State state = Threads::state(o); // acquire: an ended thread's code is there
		// Throttled: it runs again when its budget is back.
		i.state = state == sched::State::Throttled ? uint32_t(KAOS_THREAD_READY) : uint32_t(state);
		i.exit_code = state == sched::State::Exited ? o.exit_code : 0;
		i.cpu_time_ns = Sched::cpu_time(o);
		i.last_core = Sched::last_core(o);
		i.stop_count = W::load32(&o.stop_count, sync::Order::relaxed);
		const typename Debug::Seen seen = Debug::look(o);
		i.wait_kind = seen.wait_kind;
		i.wait_serial = seen.serial;
		i.priority = i.effective_priority = Sched::priority(o);
		{
			const Guard g(&o.lock, obj::kRankObject);
			for (uint32_t c = 0; c < sizeof(i.name); c++) {
				i.name[c] = o.name[c];
			}
		}
		return write(a.a1, i) ? KAOS_OK : KAOS_BAD_ADDRESS;
	}
	static Result thread_ctl(ThreadSlot& t, const Args& a)
	{
		switch (a.a0) {
		case KAOS_THREAD_OP_SET_NAME: {
			Pinned p;
			if (const Status s = find(t, a.a1, Kind::thread, KAOS_RIGHT_MANAGE, p);
			    s != Status::ok) {
				return s;
			}
			if (a.a3 > sched::kThreadNameMax) {
				return KAOS_INVALID;
			}
			char name[sched::kThreadNameMax]{};
			if (a.a3 != 0 && !P::copy_in(name, a.a2, a.a3)) {
				return KAOS_BAD_ADDRESS;
			}
			ThreadSlot& o = sched::thread_of(*p.obj);
			const Guard g(&o.lock, obj::kRankObject);
			for (uint32_t c = 0; c < sched::kThreadNameMax; c++) {
				o.name[c] = name[c];
			}
			return KAOS_OK;
		}
		case KAOS_THREAD_OP_KILL: {
			Pinned p;
			if (const Status s = find(t, a.a1, Kind::thread, KAOS_RIGHT_DESTROY, p);
			    s != Status::ok) {
				return s;
			}
			ThreadSlot& o = sched::thread_of(*p.obj);
			if (&o == &t) {
				return KAOS_INVALID; // thread_exit
			}
			Sched::kill(o, int64_t(a.a2));
			return KAOS_OK;
		}
		default:
			return KAOS_UNSUPPORTED;
		}
	}
	// ---- Domains -----------------------------------------------------------------------------

	// A child of the caller's domain, with no more authority than it has (LLD-02.1 §2.6).
	static Result domain_create(uint32_t core, ThreadSlot& t, const Args& a)
	{
		if ((a.a0 & ~kAuthorities) != 0 || a.a1 != 0) {
			return KAOS_INVALID;
		}
		const uint32_t mine = kFlawKeepsAuthorities ? ~0u : domain(t).authorities;
		uint64_t h = 0, koid = 0;
		const Status s = Threads::domain_create(t.domain, uint32_t(a.a0) & mine, kDomainRights,
		                                        table(t), P::koids(core), h, &koid);
		return {uint32_t(s), h, koid};
	}
	// Returns at once: the reap does the work (LLD-02.3 §4.12). To a thread of that domain it does
	// not return.
	static Result domain_kill(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		if (const Status s = find(t, a.a0, Kind::domain, KAOS_RIGHT_KILL, p); s != Status::ok) {
			return s;
		}
		const Status s = Sched::Reap::kill(object::domain_of(*p.obj), int64_t(a.a1));
		if (s == Status::ok && p.obj == &domain(t).header) {
			Sched::exit_self(t, int64_t(a.a1));
		}
		return s;
	}
	// Where the faults of a domain's threads go: an Endpoint, or a session of one.
	static Result fault_bind(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		if (const Status s = find(t, a.a0, Kind::domain, KAOS_RIGHT_MANAGE, p); s != Status::ok) {
			return s;
		}
		obj::Resolved to{};
		if (a.a1 != 0) {
			if (const Status s = Ipc::find_callable(t, a.a1, to); s != Status::ok) {
				return s;
			}
		}
		return ipc::Faults<P>::bind(object::domain_of(*p.obj), a.a1 != 0 ? &to : nullptr);
	}

	// ---- Debugging (LLD-02.7) ----------------------------------------------------------------

	static Result debug_ctl(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		switch (a.a0) {
		case KAOS_DEBUG_OP_THREADS:
		case KAOS_DEBUG_OP_OPEN:
		case KAOS_DEBUG_OP_MEM_READ:
		case KAOS_DEBUG_OP_MEM_WRITE: {
			const uint32_t right =
			    a.a0 == KAOS_DEBUG_OP_MEM_WRITE ? KAOS_RIGHT_DEBUG : KAOS_RIGHT_INSPECT;
			if (const Status s = find(t, a.a1, Kind::domain, right, p); s != Status::ok) {
				return s;
			}
			object::DomainSlot& d = object::domain_of(*p.obj);
			return a.a0 == KAOS_DEBUG_OP_THREADS ? debug_threads(t, d, a)
			       : a.a0 == KAOS_DEBUG_OP_OPEN  ? debug_open(t, d, p.rights, a.a2)
			                                     : debug_words(d, a);
		}
		case KAOS_DEBUG_OP_STOP:
		case KAOS_DEBUG_OP_RESUME:
		case KAOS_DEBUG_OP_REGS_GET:
		case KAOS_DEBUG_OP_REGS_SET: {
			const uint32_t right =
			    a.a0 == KAOS_DEBUG_OP_REGS_GET ? KAOS_RIGHT_INSPECT : KAOS_RIGHT_DEBUG;
			if (const Status s = find(t, a.a1, Kind::thread, right, p); s != Status::ok) {
				return s;
			}
			ThreadSlot& o = sched::thread_of(*p.obj);
			if (&o == &t) {
				return KAOS_INVALID;
			}
			return a.a0 == KAOS_DEBUG_OP_REGS_GET || a.a0 == KAOS_DEBUG_OP_REGS_SET
			           ? debug_regs(o, a)
					   : debug_stop(o, a.a0 == KAOS_DEBUG_OP_STOP);
		}
		default:
			return KAOS_UNSUPPORTED; // INTERPOSE: P2
		}
	}
	static Result debug_threads(ThreadSlot& t, object::DomainSlot& d, const Args& a)
	{
		if (a.a4 == 0 || a.a4 > KAOS_DEBUG_MAX_THREADS) {
			return KAOS_INVALID;
		}
		uint64_t koids[KAOS_DEBUG_MAX_THREADS];
		typename Debug::Walk walk{t.step_index, t.step_cursor};
		uint32_t n = 0;
		uint64_t next = 0;
		if (!Debug::threads(d, a.a2, walk, koids, uint32_t(a.a4), n, next)) {
			t.step_index = walk.thread;
			t.step_cursor = walk.koid;
			return vm::kAgain;
		}
		if (a.a3 % 8 != 0 || (n != 0 && !P::copy_out(a.a3, koids, n * sizeof(koids[0])))) {
			return KAOS_BAD_ADDRESS;
		}
		return {KAOS_OK, n, next};
	}
	static Result debug_open(ThreadSlot& t, object::DomainSlot& d, uint32_t rights, uint64_t koid)
	{
		typename Debug::Walk walk{t.step_index, t.step_cursor};
		Pinned found;
		if (!Debug::find(d, koid, walk, found)) {
			t.step_index = walk.thread;
			t.step_cursor = walk.koid;
			return vm::kAgain;
		}
		if (found.obj == nullptr) {
			return KAOS_INVALID;
		}
		uint64_t h = 0;
		const Status s = k().install(table(t), *found.obj, found.gen,
		                             KAOS_RIGHT_INSPECT | (rights & KAOS_RIGHT_DEBUG), true, h);
		return {uint32_t(s), h};
	}
	static Result debug_words(object::DomainSlot& d, const Args& a)
	{
		if (a.a2 % 8 != 0 || a.a4 == 0 || a.a4 > KAOS_DEBUG_MAX_WORDS) {
			return KAOS_INVALID;
		}
		const auto n = uint32_t(a.a4);
		uint64_t w[KAOS_DEBUG_MAX_WORDS];
		const bool store = a.a0 == KAOS_DEBUG_OP_MEM_WRITE;
		if (a.a3 % 8 != 0 || (store && !P::copy_in(w, a.a3, n * sizeof(w[0])))) {
			return KAOS_BAD_ADDRESS;
		}
		if (const uint32_t s = Vm::words(d, a.a2, w, n, store); s != KAOS_OK) {
			return s;
		}
		return store || P::copy_out(a.a3, w, n * sizeof(w[0])) ? KAOS_OK : KAOS_BAD_ADDRESS;
	}
	static Result debug_stop(ThreadSlot& o, bool stop)
	{
		uint32_t count = 0;
		const Status s = stop ? Sched::stop(o, count) : Sched::resume(o, count);
		return {uint32_t(s), count};
	}
	static Result debug_regs(ThreadSlot& o, const Args& a)
	{
		kaos_regs r{};
		typename Debug::Seen seen;
		if (a.a0 == KAOS_DEBUG_OP_REGS_SET) {
			if (!read(a.a2, r)) {
				return KAOS_BAD_ADDRESS;
			}
			const uint32_t s = Debug::regs_set(o, r, seen);
			return {s, seen.wait_kind};
		}
		if (const uint32_t s = Debug::regs_get(o, r, seen); s != KAOS_OK) {
			return s;
		}
		if (!write(a.a2, r)) {
			return KAOS_BAD_ADDRESS;
		}
		return {KAOS_OK, seen.wait_kind, seen.serial, seen.flags, seen.cause};
	}
	static Result domain_info(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		if (const Status s = find(t, a.a0, Kind::domain, KAOS_RIGHT_INSPECT, p); s != Status::ok) {
			return s;
		}
		object::DomainSlot& d = object::domain_of(*p.obj);
		kaos_domain_info i{};
		i.koid = W::load(&d.header.koid, sync::Order::relaxed);
		{
			const Guard g(&d.header.lock, obj::kRankLife);
			i.state = uint32_t(d.life);
			i.exit_code = d.life == object::Life::reaped ? d.exit_code : 0;
			i.live_threads = d.live_threads;
		}
		i.authorities = d.authorities;
		i.frames_used = W::load(&d.frames_used, sync::Order::relaxed);
		i.frames_reserve = d.frames_reserve;
		i.frames_limit = d.frames_limit;
		return write(a.a1, i) ? KAOS_OK : KAOS_BAD_ADDRESS;
	}

	// ---- Signals and wait sets (LLD-02.9) ----------------------------------------------------

	static Result signal_create(uint32_t core, ThreadSlot& t, const Args& a)
	{
		if (a.a0 != 0) {
			return a.a0 == KAOS_SIGNAL_TIMELINE ? KAOS_UNSUPPORTED : KAOS_INVALID;
		}
		uint64_t h = 0;
		const Status s = Wait::signal_create(core, t.domain, a.a1, kSignalRights, table(t), h);
		return {uint32_t(s), h};
	}
	static Result signal_raise(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		if (const Status s = find(t, a.a0, Kind::signal, KAOS_RIGHT_RAISE, p); s != Status::ok) {
			return s;
		}
		return Wait::raise(wait::signal_of(*p.obj), a.a1);
	}
	static Result signal_wait(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		if (const Status s = find(t, a.a0, Kind::signal, KAOS_RIGHT_WAIT, p); s != Status::ok) {
			return s;
		}
		uint64_t taken = 0;
		const uint32_t s = Wait::signal_wait(t, p, a.a1, a.a2, taken);
		return {s, taken};
	}
	static Result waitset_create(uint32_t core, ThreadSlot& t)
	{
		uint64_t h = 0;
		const Status s = Wait::set_create(core, t.domain, kSetRights, table(t), h);
		return {uint32_t(s), h};
	}
	static Result waitset_watch(uint32_t core, ThreadSlot& t, const Args& a)
	{
		Pinned set, src;
		if (const Status s = find(t, a.a0, Kind::wait_set, KAOS_RIGHT_WATCH, set);
		    s != Status::ok) {
			return s;
		}
		obj::Resolved r{};
		if (const Status s = obj::resolve<W>(table(t), a.a1, 0, 0, r); s != Status::ok) {
			return s;
		}
		const uint32_t right = Wait::sources[r.kind].right;
		if (right == 0) {
			return KAOS_BAD_HANDLE;
		}
		if ((r.rights & right) == 0) {
			return KAOS_NO_RIGHTS;
		}
		if (const Status s = k().pin_named(r, src); s != Status::ok) {
			return s;
		}
		return a.a2 != 0 ? Wait::watch(core, set, src, a.a2, a.a3) : Wait::unwatch(set, src);
	}
	static Result waitset_wait(ThreadSlot& t, const Args& a)
	{
		Pinned p;
		if (const Status s = find(t, a.a0, Kind::wait_set, KAOS_RIGHT_WAIT, p); s != Status::ok) {
			return s;
		}
		if (a.a2 == 0 || a.a2 > KAOS_WAITSET_MAX_EVENTS) {
			return KAOS_INVALID;
		}
		// Whether it can be written is found when there is something to write.
		const uint64_t first = a.a1 & ~(mem::kPageSize - 1);
		const uint64_t last = (a.a1 + a.a2 * sizeof(kaos_wait_event) - 1) & ~(mem::kPageSize - 1);
		if (a.a1 % 8 != 0 || last < first ||
		    !crucible::sv::user_range(domain(t).space, first, last - first + mem::kPageSize)) {
			return KAOS_BAD_ADDRESS;
		}
		uint32_t n = 0;
		const uint32_t s = Wait::set_wait(t, p, a.a1, a.a2, a.a3, n);
		return {s, n};
	}

	static Result doorbell_ctl(uint32_t core, ThreadSlot& t, const Args& a)
	{
		Pinned p;
		switch (a.a0) {
		case KAOS_DOORBELL_OP_CREATE: {
			if (const Status s = find(t, a.a1, Kind::signal, KAOS_RIGHT_MANAGE, p);
			    s != Status::ok) {
				return s;
			}
			uint64_t manager = 0, ringer = 0;
			const Status s = Doorbell::create(core, t.domain, p, a.a2, table(t), manager, ringer);
			return {uint32_t(s), manager, ringer};
		}
		case KAOS_DOORBELL_OP_RING:
			if (const Status s = find(t, a.a1, Kind::doorbell, KAOS_RIGHT_SIGNAL, p);
			    s != Status::ok) {
				return s;
			}
			return Doorbell::ring(wait::doorbell_of(*p.obj));
		default:
			return KAOS_UNSUPPORTED;
		}
	}
	static Result addr_wait(ThreadSlot& t, const Args& a)
	{
		if (a.a3 != 0) {
			return KAOS_UNSUPPORTED; // an owner: P2
		}
		if (a.a0 % 4 != 0) {
			return KAOS_INVALID;
		}
		const uint32_t s = AddrWait::wait(t, domain(t), a.a0, uint32_t(a.a1), a.a2);
		if (s != wait::kAbsent) {
			return s;
		}
		uint32_t word = 0; // brings its page
		return P::copy_in(&word, a.a0, sizeof(word)) ? vm::kAgain : uint32_t(KAOS_BAD_ADDRESS);
	}
	static Result addr_wake(ThreadSlot& t, const Args& a)
	{
		if (a.a0 % 4 != 0) {
			return KAOS_INVALID;
		}
		wait::Scan at{};
		if (t.step_cursor != 0) {
			at = {t.step_cursor, t.step_gen, t.step_index, uint32_t(t.wait_key2)};
		}
		const uint32_t s = AddrWait::wake(domain(t), a.a0, a.a1, at);
		if (s != KAOS_OK) {
			return s;
		}
		if (at.seq != 0) {
			t.step_cursor = at.seq;
			t.step_gen = at.last;
			t.step_index = at.thread;
			t.wait_key2 = at.woken;
			return vm::kAgain;
		}
		return {s, at.woken};
	}

	// ---- Hardware (LLD-02.6) -----------------------------------------------------------------

	static Result lease_ctl(uint32_t core, ThreadSlot& t, const Args& a)
	{
		if (a.a0 == KAOS_LEASE_OP_ROOT) {
			if (!has(t, KAOS_AUTH_HARDWARE)) {
				return KAOS_NO_RIGHTS;
			}
			uint64_t h = 0;
			const Status s = Hw::root(core, t.domain, table(t), h);
			return {uint32_t(s), h};
		}
		struct Need {
			Kind kind = Kind::none; // none: not built
			uint32_t right = 0;
		};
		const Need need = [&]() -> Need {
			switch (a.a0) {
			case KAOS_LEASE_OP_WINDOW:
			case KAOS_LEASE_OP_LINE:
			case KAOS_LEASE_OP_STREAM:
			case KAOS_LEASE_OP_TRAP:
			case KAOS_LEASE_OP_DONE:
			case KAOS_LEASE_OP_DESTROY_DERIVED:
			case KAOS_LEASE_OP_MSI:
			case KAOS_LEASE_OP_STOP_BEGIN:
			case KAOS_LEASE_OP_STOP_PROVED:
				return {Kind::lease, KAOS_RIGHT_MANAGE};
			case KAOS_LEASE_OP_DIVIDE:
			case KAOS_LEASE_OP_PART_OFFER:
				return {Kind::lease, KAOS_RIGHT_DIVIDE};
			case KAOS_LEASE_OP_PART_CLAIM:
				return {Kind::part, KAOS_RIGHT_CLAIM};
			case KAOS_LEASE_OP_PLATFORM:
			case KAOS_LEASE_OP_STATE:
			case KAOS_LEASE_OP_UNCONFINED:
				return {Kind::lease, KAOS_RIGHT_INSPECT};
			case KAOS_LEASE_OP_END:
				return {Kind::lease, KAOS_RIGHT_DESTROY};
			case KAOS_LEASE_OP_ACK:
			case KAOS_LEASE_OP_LINE_MASK:
			case KAOS_LEASE_OP_LINE_MODERATE:
				return {Kind::line, KAOS_RIGHT_ACK};
			case KAOS_LEASE_OP_INFO:
				return {Kind::line, KAOS_RIGHT_INSPECT};
			case KAOS_LEASE_OP_TRAP_CALL:
				return {Kind::trap, KAOS_RIGHT_CALL};
			case KAOS_LEASE_OP_ATTACH:
			case KAOS_LEASE_OP_DETACH:
			case KAOS_LEASE_OP_STREAM_SYNC:
				return {Kind::stream, KAOS_RIGHT_ATTACH};
			default:
				return {};
			}
		}();
		if (need.kind == Kind::none) {
			return KAOS_UNSUPPORTED;
		}
		Pinned p;
		if (const Status s = find(t, a.a1, need.kind, need.right, p); s != Status::ok) {
			return s;
		}
		uint64_t h = 0;
		switch (a.a0) {
		case KAOS_LEASE_OP_WINDOW: {
			const uint32_t s = Hw::window(core, t.domain, p, a.a2, a.a3, a.a4, table(t), h);
			return {s, h};
		}
		case KAOS_LEASE_OP_LINE: {
			const uint32_t s = Hw::line(core, t.domain, p, a.a2, table(t), h);
			return {s, h};
		}
		case KAOS_LEASE_OP_STREAM: {
			const uint32_t s = Hw::stream(core, t.domain, p, a.a2, table(t), h);
			return {s, h};
		}
		case KAOS_LEASE_OP_TRAP: {
			const uint32_t s = Hw::trap(core, t.domain, p, a.a2, table(t), h);
			return {s, h};
		}
		case KAOS_LEASE_OP_TRAP_CALL: {
			const uint32_t s = Hw::trap_call(p, a.a2, a.a3, a.a4, h);
			return {s, h};
		}
		case KAOS_LEASE_OP_ATTACH: {
			kaos_attach_req q{};
			if (!read(a.a2, q) || a.a3 % 8 != 0) {
				return KAOS_BAD_ADDRESS;
			}
			Pinned m;
			if (t.step_kind == StepKind::None) {
				if (const Status s = find(t, q.memory, Kind::memory,
				                          uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE, m);
				    s != Status::ok) {
					return s;
				}
			}
			const uint32_t s = Hw::attach(t, p, q, m, a.a3, h);
			return s == KAOS_OK ? Result{s, h, q.page_count} : Result{s};
		}
		case KAOS_LEASE_OP_DETACH:
			return Hw::detach(t, p, a.a2);
		case KAOS_LEASE_OP_STREAM_SYNC:
			return Hw::stream_sync(p, a.a2, a.a3, a.a4, a.a5, t.step_cursor);
		case KAOS_LEASE_OP_ACK:
			return Hw::ack(p);
		case KAOS_LEASE_OP_INFO: {
			uint64_t last = 0, count = 0, source = 0;
			Hw::info(p, last, count, source);
			return {KAOS_OK, last, count, source};
		}
		case KAOS_LEASE_OP_PLATFORM: {
			kaos_platform_fb fb{};
			P::platform_fb(fb);
			if (!Hw::covers(p, fb.phys, fb.size)) {
				return KAOS_NO_RIGHTS;
			}
			return write(a.a2, fb) ? KAOS_OK : KAOS_BAD_ADDRESS;
		}
		case KAOS_LEASE_OP_STATE:
			return {KAOS_OK, Hw::abi_state(hw::lease_of(*p.obj))};
		case KAOS_LEASE_OP_END:
			return Hw::end(p, a.a2);
		case KAOS_LEASE_OP_DONE:
			return Hw::done(p);
		case KAOS_LEASE_OP_MSI: {
			uint64_t address = 0, data = 0;
			const uint32_t s = Hw::msi(core, t.domain, p, a.a2, table(t), h, address, data);
			return s == KAOS_OK ? Result{s, h, address, data} : Result{s};
		}
		case KAOS_LEASE_OP_DIVIDE: {
			kaos_lease_spec spec{};
			if (!read(a.a2, spec)) {
				return KAOS_BAD_ADDRESS;
			}
			const uint32_t s = Hw::divide(core, t.domain, p, spec, a.a3, table(t), h);
			return {s, h};
		}
		case KAOS_LEASE_OP_PART_OFFER: {
			kaos_lease_spec spec{};
			std::array<Pinned, KAOS_PART_OFFER_MAX_SUPPLIES> supplies{};
			if (a.a4 > supplies.size()) {
				return KAOS_INVALID;
			}
			if (!read(a.a2, spec)) {
				return KAOS_BAD_ADDRESS;
			}
			if (const Result r = supplies_at(t, a.a3, a.a4, supplies.data()); r.status != KAOS_OK) {
				return r;
			}
			const uint32_t s = Hw::part_offer(core, t.domain, p, spec, supplies.data(),
			                                  uint32_t(a.a4), a.a5, table(t), h);
			return {s, h};
		}
		case KAOS_LEASE_OP_PART_CLAIM: {
			const uint32_t s = Hw::part_claim(core, t.domain, p, table(t), h);
			return {s, h};
		}
		case KAOS_LEASE_OP_LINE_MASK:
			return Hw::line_mask(p, a.a2);
		case KAOS_LEASE_OP_LINE_MODERATE:
			return Hw::line_moderate(p, a.a2);
		case KAOS_LEASE_OP_UNCONFINED:
			return unconfined(t, a);
		case KAOS_LEASE_OP_STOP_BEGIN: {
			const uint32_t s = Hw::stop_begin(p, a.a2, h);
			return {s, h};
		}
		case KAOS_LEASE_OP_STOP_PROVED: {
			const uint32_t s = Hw::stop_proved(p, a.a2, a.a3, h);
			return {s, h};
		}
		default: { // DESTROY_DERIVED
			Pinned what;
			Status s = find(t, a.a2, Kind::window, 0, what);
			if (s == Status::bad_handle) {
				s = find(t, a.a2, Kind::line, 0, what);
			}
			if (s == Status::bad_handle) {
				s = find(t, a.a2, Kind::stream, 0, what);
			}
			if (s == Status::bad_handle) {
				s = find(t, a.a2, Kind::trap, 0, what);
			}
			return s != Status::ok ? uint32_t(s) : Hw::destroy_derived(p, what);
		}
		}
	}

	// By steps: where the list was, and above that how many it has had.
	static Result unconfined(ThreadSlot& t, const Args& a)
	{
		std::array<kaos_unconfined, 8> some{};
		auto at = uint32_t(t.step_cursor);
		uint64_t n = t.step_cursor >> 32;
		const uint32_t got = Hw::unconfined(at, some.data(), some.size());
		for (uint32_t i = 0; i < got; i++, n++) {
			if (n < a.a3 && !write(a.a2 + n * sizeof(kaos_unconfined), some[i])) {
				return KAOS_BAD_ADDRESS;
			}
		}
		if (at < Hw::kUnconfinedPlaces) {
			t.step_cursor = n << 32 | at;
			return vm::kAgain;
		}
		return {KAOS_OK, n, Hw::lost_pages()};
	}
	static Result supplies_at(ThreadSlot& t, uint64_t va, uint64_t n, Pinned* out)
	{
		for (uint64_t i = 0; i < n; i++) {
			uint64_t h = 0;
			if (!read(va + i * sizeof(h), h)) {
				return KAOS_BAD_ADDRESS;
			}
			if (const Status s = find(t, h, Kind::supply, KAOS_RIGHT_BIND, out[i]);
			    s != Status::ok) {
				return s;
			}
		}
		return KAOS_OK;
	}
	static Result supply_ctl(uint32_t core, ThreadSlot& t, const Args& a)
	{
		uint64_t out = 0;
		if (a.a0 == KAOS_SUPPLY_OP_CREATE) {
			std::array<Pinned, KAOS_SUPPLY_MAX_PARENTS> parents{};
			if (a.a2 > parents.size() || a.a3 != 0) {
				return KAOS_INVALID;
			}
			if (a.a2 == 0 && !has(t, KAOS_AUTH_HARDWARE)) {
				return KAOS_NO_RIGHTS;
			}
			if (const Result r = supplies_at(t, a.a1, a.a2, parents.data()); r.status != KAOS_OK) {
				return r;
			}
			const uint32_t s =
			    Supply::create(core, t.domain, parents.data(), uint32_t(a.a2), table(t), out);
			return {s, out};
		}
		if (a.a0 > KAOS_SUPPLY_OP_DONE) {
			return KAOS_UNSUPPORTED;
		}
		Pinned p;
		const uint32_t right = a.a0 == KAOS_SUPPLY_OP_BIND ? KAOS_RIGHT_BIND : KAOS_RIGHT_END;
		if (const Status s = find(t, a.a1, Kind::supply, right, p); s != Status::ok) {
			return s;
		}
		if (a.a0 == KAOS_SUPPLY_OP_BIND) {
			Pinned lease;
			if (const Status s = find(t, a.a2, Kind::lease, KAOS_RIGHT_MANAGE, lease);
			    s != Status::ok) {
				return s;
			}
			return Supply::bind(core, t.domain, p, lease);
		}
		const uint32_t s =
		    a.a0 == KAOS_SUPPLY_OP_END ? Supply::end(p, a.a2, out) : Supply::done(p, out);
		return {s, out};
	}

	static Result log_write(ThreadSlot& t, const Args& a)
	{
		if (!has(t, KAOS_AUTH_LOG)) {
			return KAOS_NO_RIGHTS;
		}
		if (a.a1 > KAOS_LOG_WRITE_MAX) {
			return KAOS_INVALID;
		}
		return a.a1 == 0 ? uint32_t(KAOS_OK) : P::log_write(a.a0, a.a1);
	}
};

} // namespace kaos::core
