// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Leases, windows, lines, streams and traps (LLD-02.6 §4.1-§4.7, §4.11, §4.12).
//
// A LEASE is the right to a part of the machine, and what is made from it (a window, a line, a
// stream) is DERIVED: it holds a reference on the lease and is on its list. A lease ends in order.
// Its holder is asked (Quiescing), then everything derived is destroyed (Severing), and when the
// last of it is torn down, every core's TLB included, it is Clear: nothing reaches the device
// through it.
//
// SEVERING needs no thread of its own. Whoever begins it destroys the first kStepUnits objects.
// If more are left, those go to the reclaim queue, whose thread destroys the next as it tears
// each down. So while the list has something, some object's teardown is still to come, and the
// last teardown of all makes the lease Clear.
//
// Locks: the lease's and a derived object's are both rank 40, never held together. Nothing is
// destroyed, released or posted under a lock.
#pragma once

#include "../intc/intc.hpp"
#include "../vm/vm.hpp"
#include "../wait/wait.hpp"
#include "slots.hpp"
#include "stream.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/structs.h>

namespace kaos::core::hw {

// Pa: physical bytes from `pa`.
template <class P>
concept HwPlatform = wait::WaitPlatform<P> && vm::VmPlatform<P> &&
                     requires(uint64_t pa, uint32_t s, uint64_t gen, uint32_t& core,
                              kaos_platform_fb& fb, Reach& reach) {
	                     // Not a page of the kernel's own, nor RAM it manages (§4.1).
	                     { P::window_allowed(pa, pa) } -> std::same_as<bool>;
	                     { P::console_covers(pa, pa) } -> std::same_as<bool>;
	                     { P::console_yield() } -> std::same_as<void>;
	                     { P::console_resume() } -> std::same_as<void>;
	                     { P::lease_quiesce_ns() } -> std::same_as<uint64_t>;
	                     { P::platform_fb(fb) } -> std::same_as<void>;
	                     // What the device `gen` gets at; whether the caches see what it does.
	                     { P::stream_facts(gen, reach) } -> std::same_as<bool>;
	                     // Its last attachment is over: for a test's record of the handovers.
	                     { P::stream_over(gen, true) } -> std::same_as<void>;
	                     // Resets the machine or turns it off; returns only if the firmware
	                     // refuses.
	                     { P::system_reset_works() } -> std::same_as<bool>;
	                     { P::system_reset(s) } -> std::same_as<void>;
	                     { P::clock_set(gen, gen) } -> std::same_as<void>;
	                     // The controller's side of a line (LLD-01.4 §5.2).
	                     { P::line_bind(s, s, gen, core) } -> std::same_as<intc::Status>;
	                     { P::line_ack(s) } -> std::same_as<void>;
	                     { P::line_kill(s) } -> std::same_as<void>;
	                     { P::line_unbind(s) } -> std::same_as<void>;
                     };

// The controls of the tests and the models.
struct HwFlaws {
	bool clear_early = false;   // Clear once everything is killed, torn down or not
	bool sever_twice = false;   // severing begins without a look at whether it has
	bool ack_unmasks = false;   // an ACK lets the line fire before it takes the last event back
	bool fire_unpinned = false; // a delivery goes to whatever line is in the slot now
	bool sever_once = false;    // what the first step leaves is left
	bool trap_unmasked = false; // a trap calls what its mask has not
};
template <class W> consteval HwFlaws hw_flaws_of()
{
	if constexpr (requires { W::hw_flaws; }) {
		return W::hw_flaws;
	} else {
		HwFlaws f{};
#ifdef KAOS_HW_FLAW_CLEAR_EARLY
		f.clear_early = true;
#endif
#ifdef KAOS_HW_FLAW_SEVER_ONCE
		f.sever_once = true;
#endif
#ifdef KAOS_HW_FLAW_TRAP_UNMASKED
		f.trap_unmasked = true;
#endif
#ifdef KAOS_HW_FLAW_FIRE_UNPINNED
		f.fire_unpinned = true;
#endif
		return f;
	}
}

template <HwPlatform P, class S = sched::Scheduler<P>> class Hw
{
  public:
	using W = typename P::W;
	using Order = sync::Order;
	using Status = obj::Status;
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Pinned = typename Kernel::Pinned;
	using Wait = wait::Wait<P, S>;
	using Vm = vm::Vm<P>;

	static constexpr uint32_t kLeaseRights =
	    uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_DMA_DIRECT | KAOS_RIGHT_DIVIDE;
	static constexpr uint32_t kWindowRights = uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT |
	                                          KAOS_RIGHT_MAP_READ | KAOS_RIGHT_MAP_WRITE;
	static constexpr uint32_t kLineRights =
	    uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_WAIT | KAOS_RIGHT_ACK;

	static constexpr uint32_t kStreamRights =
	    uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_ATTACH;

	static void init()
	{
		using K = object::Kinds<W>;
		K::ops[kLease] = {
		    .counted_right = KAOS_RIGHT_MANAGE,
		    .side = [](obj::ObjectHeader& o) { return &lease_of(o).side; },
		    .on_side_zero = [](obj::ObjectHeader& o) { sever(o, kLeaseForced); },
		    .on_kill = [](obj::ObjectHeader& o) { sever(o, kLeaseForced); },
		    .teardown_small = lease_quiet,
		    .teardown_step = lease_ends,
		};
		K::ops[kWindow] = {
		    .on_kill = unlink, .teardown_small = window_quiet, .teardown_step = window_ends};
		K::ops[kLine] = {
		    .on_kill = line_killed, .teardown_small = nothing_waits, .teardown_step = line_ends};
		K::ops[kStream] = {
		    .on_kill = stream_killed, .teardown_small = stream_quiet, .teardown_step = stream_ends};
		K::ops[kTrap] = {.on_kill = unlink,
		                 .teardown_small = nothing_waits,
		                 .teardown_step = [](obj::ObjectHeader& o) {
			                 derived_gone(o);
			                 return true;
		                 }};
		Wait::sources[kLease] = {
		    .right = KAOS_RIGHT_INSPECT,
		    .head = [](obj::ObjectHeader& o) { return &lease_of(o).watch_head; },
		    .count = [](obj::ObjectHeader& o) { return &lease_of(o).watch_count; },
		    .now =
		        [](obj::ObjectHeader& o) {
			        const LeaseState s = state(lease_of(o));
			        return s == LeaseState::Quiescing || s == LeaseState::Severing
			                   ? uint64_t{KAOS_WS_QUIESCING}
						   : s == LeaseState::Clear ? uint64_t{KAOS_WS_CLEAR}
							                        : 0;
		        },
		};
		Wait::sources[kLine] = {
		    .right = KAOS_RIGHT_WAIT,
		    .head = [](obj::ObjectHeader& o) { return &line_of(o).watch_head; },
		    .count = [](obj::ObjectHeader& o) { return &line_of(o).watch_count; },
		    .now =
		        [](obj::ObjectHeader& o) {
			        return (line_of(o).st & kLineDelivered) != 0 ? uint64_t{KAOS_WS_FIRED} : 0;
		        },
		};
		S::register_timer(sched::TimerClass::Lease,
		                  {.kind = kLease,
		                   .node = [](obj::ObjectHeader& o) { return &lease_of(o).timer; },
		                   .expire = deadline_passed});
	}

	static LeaseState state(const LeaseSlot& l)
	{
		return LeaseState(__atomic_load_n(&l.state, __ATOMIC_ACQUIRE));
	}
	// STATE's answer: KAOS_LEASE_*.
	static uint64_t abi_state(const LeaseSlot& l)
	{
		const LeaseState s = state(l);
		return s == LeaseState::Clear  ? uint64_t{KAOS_LEASE_CLEAR}
		       : s == LeaseState::Held ? uint64_t{KAOS_LEASE_HELD}
		                               : uint64_t{KAOS_LEASE_QUIESCING};
	}

	// ---- Making (§4.1, §4.4, §4.5.1) ---------------------------------------------------------

	static Status root(uint32_t core, uint32_t owner, obj::CapTable& into, uint64_t& h)
	{
		return k().create(
		    kLease, owner,
		    [](obj::ObjectHeader& o) {
			    zero<LeaseSlot>(o);
			    lease_of(o).state = uint8_t(LeaseState::Held);
			    lease_of(o).flags = kLeaseRoot;
		    },
		    kLeaseRights, into, P::koids(core), h);
	}

	static uint32_t window(uint32_t core, uint32_t owner, const Pinned& lease, uint64_t phys,
	                       uint64_t pages, uint64_t flags, obj::CapTable& into, uint64_t& h)
	{
		constexpr uint64_t kPhysEnd = uint64_t{1} << 56;
		if ((flags & ~uint64_t{KAOS_LEASE_WINDOW_WC}) != 0 || pages == 0 ||
		    pages > kWindowPagesMax || phys % mem::kPageSize != 0 || phys >= kPhysEnd ||
		    pages > (kPhysEnd - phys) / mem::kPageSize) {
			return KAOS_INVALID;
		}
		if (flags != 0) {
			return KAOS_UNSUPPORTED;
		}
		if (state(lease_of(*lease.obj)) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		const uint64_t bytes = pages * mem::kPageSize;
		if (!P::window_allowed(phys, bytes)) {
			return KAOS_NO_RIGHTS;
		}
		Pinned made;
		if (const Status s = make<WindowSlot>(
		        core, owner, lease, kWindow, P::console_covers(phys, bytes),
		        [&](WindowSlot& w) {
			        w.phys = phys;
			        w.pages = pages;
			        w.attr = uint8_t(vm::sv::Attr::Device);
		        },
		        made);
		    s != Status::ok) {
			return uint32_t(s);
		}
		return uint32_t(give(made, kWindowRights, into, h));
	}

	static uint32_t line(uint32_t core, uint32_t owner, const Pinned& lease, uint64_t source,
	                     obj::CapTable& into, uint64_t& h)
	{
		if (source == 0 || source > ~uint32_t{0}) {
			return KAOS_INVALID;
		}
		Pinned made;
		if (const Status s = make<LineObject>(
		        core, owner, lease, kLine, false,
		        [&](LineObject& n) { n.source = uint32_t(source); }, made);
		    s != Status::ok) {
			return uint32_t(s);
		}
		LineObject& n = line_of(*made.obj);
		uint32_t s = KAOS_REVOKED; // the lease was severed as it was made
		{
			const Guard g(&n.header.lock, obj::kRankObject);
			if ((n.st & kLineDying) == 0) {
				uint32_t to = 0;
				const intc::Status b = P::line_bind(n.source, k().index_of(n.header), made.gen, to);
				s = b == intc::Status::ok      ? uint32_t{KAOS_OK}
				    : b == intc::Status::busy  ? uint32_t{KAOS_BUSY}
				    : b == intc::Status::limit ? uint32_t{KAOS_LIMIT}
				                               : uint32_t{KAOS_INVALID};
				if (s == KAOS_OK) {
					n.core = uint16_t(to);
					n.st |= kLineBound;
				}
			}
		}
		if (s != KAOS_OK) {
			k().release_ref(n.header, made.gen);
			return s;
		}
		return uint32_t(give(made, kLineRights, into, h));
	}

	static uint32_t stream(uint32_t core, uint32_t owner, const Pinned& lease, uint64_t device_id,
	                       obj::CapTable& into, uint64_t& h)
	{
		Reach reach{};
		const bool coherent = P::stream_facts(device_id, reach);
		Pinned made;
		if (const Status s = make<StreamSlot>(
		        core, owner, lease, kStream, false,
		        [&](StreamSlot& x) {
			        x.device_id = device_id;
			        x.reach = reach;
			        x.flags = uint16_t(kStreamDirect | (coherent ? 0u : kStreamNoncoherent));
		        },
		        made, [&](LeaseSlot& l) { return enlist(l, *made.obj); });
		    s != Status::ok) {
			return uint32_t(s);
		}
		return uint32_t(give(made, kStreamRights, into, h));
	}

	// ---- Traps (§4.11) -----------------------------------------------------------------------

	static constexpr uint32_t kTrapRights =
	    uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_CALL;
	static constexpr uint64_t kTrapFns = uint64_t{2} << KAOS_TRAP_FN_FW_REG;

	static uint32_t trap(uint32_t core, uint32_t owner, const Pinned& lease, uint64_t mask,
	                     obj::CapTable& into, uint64_t& h)
	{
		if (mask >= kTrapFns) {
			return KAOS_INVALID;
		}
		if ((mask >> KAOS_TRAP_FN_FW_REG & 1) != 0) {
			return KAOS_UNSUPPORTED; // Q-01.2
		}
		Pinned made;
		if (const Status s = make<TrapSlot>(
		        core, owner, lease, kTrap, false, [&](TrapSlot& x) { x.mask = uint32_t(mask); },
		        made);
		    s != Status::ok) {
			return uint32_t(s);
		}
		return uint32_t(give(made, kTrapRights, into, h));
	}
	static uint32_t trap_call(const Pinned& trap, uint64_t fn, uint64_t a, uint64_t b, uint64_t& r)
	{
		const TrapSlot& x = trap_of(*trap.obj);
		if (state(lease_at(x.link)) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		if (fn > KAOS_TRAP_FN_FW_REG) {
			return KAOS_INVALID;
		}
		if ((x.mask >> fn & 1) == 0 && !kFlaws.trap_unmasked) {
			return KAOS_NO_RIGHTS;
		}
		switch (fn) {
		case KAOS_TRAP_FN_PROBE:
			if (a > KAOS_TRAP_FN_FW_REG) {
				return KAOS_INVALID;
			}
			r = a == KAOS_TRAP_FN_PROBE || a == KAOS_TRAP_FN_CLOCK_SET ||
			    ((a == KAOS_TRAP_FN_SYSTEM_RESET || a == KAOS_TRAP_FN_SYSTEM_OFF) &&
			     P::system_reset_works());
			return KAOS_OK;
		case KAOS_TRAP_FN_SYSTEM_RESET:
			if (a > KAOS_RESET_WARM) {
				return KAOS_INVALID;
			}
			[[fallthrough]];
		case KAOS_TRAP_FN_SYSTEM_OFF:
			if (P::system_reset_works()) {
				P::system_reset(fn == KAOS_TRAP_FN_SYSTEM_OFF ? 0 : a == KAOS_RESET_WARM ? 2 : 1);
			}
			return KAOS_UNSUPPORTED;
		case KAOS_TRAP_FN_CLOCK_SET:
			if (b >= 1'000'000'000) {
				return KAOS_INVALID;
			}
			P::clock_set(a, b);
			return KAOS_OK;
		default: // the warm boot and the sampler are not built
			return KAOS_UNSUPPORTED;
		}
	}

	// ---- Streams (§4.7) ----------------------------------------------------------------------

	// ATTACH, a step at a time; `memory` is wanted for the first. The thread's step_cursor is the
	// attachment from then on, and what is refused later is undone by step_abandon.
	static uint32_t attach(sched::ThreadSlot& t, const Pinned& stream, const kaos_attach_req& q,
	                       const Pinned& memory, uint64_t out, uint64_t& id)
	{
		StreamSlot& s = stream_of(*stream.obj);
		if (q.page_count == 0 || q.page_count > KAOS_ATTACH_MAX_PAGES || q.direction == 0 ||
		    q.direction > 3 || q.reserved != 0 || q.first_page > ~uint64_t{0} >> 1) {
			return KAOS_INVALID;
		}
		if (state(lease_at(s.link)) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		if (t.step_kind == sched::StepKind::None) {
			if (!Attached::coherent(s) && crucible::cache::facts().cbom_block == 0) {
				return KAOS_UNSUPPORTED; // LLD-01.3 §4.8
			}
			if (const Status r = k().add_ref(*memory.obj); r != Status::ok) {
				return uint32_t(r);
			}
			const vm::ObjRef m{k().index_of(*memory.obj), memory.kind, {}, memory.gen};
			if (const uint32_t r = Attached::reserve(s, m, uint32_t(q.page_count), id);
			    r != KAOS_OK) {
				k().release_ref(*memory.obj, memory.gen);
				return r;
			}
			begin(t, sched::StepKind::Attach, stream, id);
		}
		id = t.step_cursor;
		AttachRec* const r = same(t, sched::StepKind::Attach, stream)
		                         ? Attached::find(s, id, AttachState::Making)
		                         : nullptr;
		Pinned m;
		if (r == nullptr || r->pages != q.page_count) {
			return KAOS_INVALID; // someone changed the call's arguments under it
		}
		if (!pin(k().header(uint8_t(obj::Kind::memory), r->memory), r->memory_gen, m)) {
			return KAOS_REVOKED;
		}
		uint64_t to[kLoanStep];
		uint32_t at = 0, n = 0;
		if (const uint32_t e =
		        Attached::lend_step(s, *r, vm::memory_of(*m.obj), q.first_page, to, at, n);
		    e != KAOS_OK) {
			return e;
		}
		if (!P::copy_out(out + at * sizeof(to[0]), to, n * sizeof(to[0]))) {
			return KAOS_BAD_ADDRESS;
		}
		if (r->done != r->pages) {
			return vm::kAgain;
		}
		Attached::publish(s, *r);
		t.step_kind = sched::StepKind::None;
		return KAOS_OK;
	}
	// DETACH, a step at a time. A lease that is asked to end waits for this, so it need not be
	// Held.
	static uint32_t detach(sched::ThreadSlot& t, const Pinned& stream, uint64_t id)
	{
		StreamSlot& s = stream_of(*stream.obj);
		if (t.step_kind == sched::StepKind::None) {
			if (state(lease_at(s.link)) > LeaseState::Quiescing) {
				return KAOS_REVOKED;
			}
			const Guard g(&s.header.lock, obj::kRankObject);
			AttachRec* const r = Attached::find(s, id, AttachState::Attached);
			if (r == nullptr) {
				return KAOS_INVALID;
			}
			r->state = AttachState::Ending;
			begin(t, sched::StepKind::Detach, stream, id);
		}
		AttachRec* const r = same(t, sched::StepKind::Detach, stream) && id == t.step_cursor
		                         ? Attached::find(s, id, AttachState::Ending)
		                         : nullptr;
		if (r == nullptr) {
			return KAOS_INVALID;
		}
		if (!Attached::end_step(s, *r, true)) {
			return vm::kAgain;
		}
		t.step_kind = sched::StepKind::None;
		return KAOS_OK;
	}
	// STREAM_SYNC, `at` bytes of it done.
	static uint32_t stream_sync(const Pinned& stream, uint64_t id, uint64_t offset, uint64_t length,
	                            uint64_t direction, uint64_t& at)
	{
		StreamSlot& s = stream_of(*stream.obj);
		if (length == 0 || direction < KAOS_SYNC_TO_DEVICE ||
		    direction > KAOS_SYNC_AFTER_DEVICE_WRITE) {
			return KAOS_INVALID;
		}
		if (length > KAOS_STREAM_SYNC_MAX) {
			return KAOS_LIMIT;
		}
		if (state(lease_at(s.link)) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		const Guard g(&s.header.lock, obj::kRankObject);
		const AttachRec* const r = Attached::find(s, id, AttachState::Attached);
		if (r == nullptr || at >= length) {
			return KAOS_INVALID;
		}
		const uint64_t bytes = r->pages * mem::kPageSize;
		if (offset > bytes || length > bytes - offset) {
			return KAOS_OUT_OF_RANGE;
		}
		if (Attached::coherent(s)) {
			return KAOS_OK;
		}
		Attached::sync_step(s, *r, offset, length, direction, at);
		return at == length ? uint32_t{KAOS_OK} : vm::kAgain;
	}
	// cap_info's aux1.
	static uint64_t stream_aux(const StreamSlot& s)
	{
		return uint64_t{KAOS_STREAM_AUX1_DIRECT} |
		       (Attached::coherent(s) ? uint64_t{KAOS_STREAM_AUX1_COHERENT} : 0);
	}
	// What a thread's call had begun when it ended without its last step. All at once: its pages
	// are 512 at most, and what is in them is nobody's now.
	static void step_abandon(sched::ThreadSlot& t)
	{
		const sched::StepKind kind = t.step_kind;
		if (kind != sched::StepKind::Attach && kind != sched::StepKind::Detach) {
			Vm::step_abandon(t);
			return;
		}
		t.step_kind = sched::StepKind::None;
		Pinned p;
		if (!pin(k().header(kStream, t.step_index), t.step_gen, p)) {
			return; // its teardown has done it, or will
		}
		StreamSlot& s = stream_of(*p.obj);
		if (AttachRec* const r = Attached::find(
		        s, t.step_cursor,
		        kind == sched::StepKind::Attach ? AttachState::Making : AttachState::Ending)) {
			while (!Attached::end_step(s, *r, false)) {
			}
		}
	}

	// ---- Lines (§4.5) ------------------------------------------------------------------------

	// What the controller claimed for the slot `l`, on the core it is routed to, with no lock held.
	static void line_fired(intc::LineSlot& l, uint64_t stamp)
	{
		obj::ObjectHeader& o = k().header(kLine, __atomic_load_n(&l.owner, __ATOMIC_RELAXED));
		const uint64_t gen = kFlaws.fire_unpinned
		                         ? obj::generation(W::load(&o.state, Order::relaxed))
		                         : __atomic_load_n(&l.owner_gen, __ATOMIC_RELAXED);
		Pinned p;
		if (!pin(o, gen, p)) {
			return; // it is dying, and masked
		}
		LineObject& n = line_of(o);
		typename Wait::Watchers to;
		{
			const Guard g(&n.header.lock, obj::kRankObject);
			// The slot may have been another line's when its owner was read.
			if ((!kFlaws.fire_unpinned && n.source != l.source) || !intc::fire(l)) {
				return;
			}
			n.st |= kLineDelivered;
			n.count++;
			n.last_ns = stamp;
			Wait::watchers(n.header, kLine, to);
		}
		Wait::post(to, KAOS_WS_FIRED, stamp);
	}
	static uint32_t ack(const Pinned& line)
	{
		LineObject& n = line_of(*line.obj);
		if (state(lease_at(n.link)) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		if constexpr (kFlaws.ack_unmasks) {
			P::line_ack(n.source);
		}
		const Guard g(&n.header.lock, obj::kRankObject);
		n.st &= uint8_t(~unsigned{kLineDelivered});
		if constexpr (!kFlaws.ack_unmasks) {
			P::line_ack(n.source); // nothing, unless it had fired
		}
		return KAOS_OK;
	}
	static void info(const Pinned& line, uint64_t& last_ns, uint64_t& count, uint64_t& source)
	{
		LineObject& n = line_of(*line.obj);
		const Guard g(&n.header.lock, obj::kRankObject);
		last_ns = n.last_ns;
		count = n.count;
		source = n.source;
	}

	// ---- The ordered end (§4.3, §4.12) -------------------------------------------------------

	static uint32_t end(const Pinned& lease, uint64_t flags)
	{
		if ((flags & ~uint64_t{KAOS_LEASE_END_GONE}) != 0) {
			return KAOS_INVALID;
		}
		LeaseSlot& l = lease_of(*lease.obj);
		if (flags == 0) {
			typename Wait::Watchers to;
			bool asked = false;
			{
				const Guard g(&l.header.lock, obj::kRankObject);
				if (state(l) == LeaseState::Held) {
					set_state(l, LeaseState::Quiescing);
					l.deadline_ns = P::now_ns() + P::lease_quiesce_ns();
					S::ktimer_arm(sched::TimerClass::Lease, l.header, l.deadline_ns);
					Wait::watchers(l.header, kLease, to);
					asked = true;
				}
			}
			if (asked) {
				Wait::post(to, KAOS_WS_QUIESCING);
				return KAOS_BUSY;
			}
		}
		sever(l.header, flags != 0 ? kLeaseGone : kLeaseForced);
		return KAOS_OK;
	}
	static uint32_t done(const Pinned& lease)
	{
		sever(*lease.obj, kLeaseDone);
		return KAOS_OK;
	}
	static uint32_t destroy_derived(const Pinned& lease, const Pinned& what)
	{
		const DerivedLink& d = link_of(*what.obj);
		if (d.lease != k().index_of(*lease.obj) || d.lease_gen != lease.gen) {
			return KAOS_INVALID;
		}
		k().destroy(*what.obj, what.gen);
		return KAOS_OK;
	}

  private:
	using Guard = obj::TicketGuard<W>;
	static constexpr HwFlaws kFlaws = hw_flaws_of<W>();
	static constexpr uint8_t kLease = uint8_t(obj::Kind::lease),
	                         kWindow = uint8_t(obj::Kind::window), kLine = uint8_t(obj::Kind::line),
	                         kStream = uint8_t(obj::Kind::stream), kTrap = uint8_t(obj::Kind::trap);
	using Attached = Attachments<P>;

	static Kernel& k() { return P::objects(); }
	static LeaseSlot& lease_at(const DerivedLink& d)
	{
		return lease_of(k().header(kLease, d.lease));
	}
	static obj::ObjectHeader& at_code(uint32_t code)
	{
		return k().header(uint8_t(code >> 24), code & 0xFF'FFFF);
	}
	static uint32_t code_of(obj::ObjectHeader& o)
	{
		return obj::reclaim_code(k().kind_of(o), k().index_of(o));
	}
	static void set_state(LeaseSlot& l, LeaseState s)
	{
		__atomic_store_n(&l.state, uint8_t(s), __ATOMIC_RELEASE);
	}
	template <class Slot> static void zero(obj::ObjectHeader& o)
	{
		auto* w = reinterpret_cast<uint64_t*>(&o);
		for (uint32_t i = obj::kHeaderBytes / 8; i < sizeof(Slot) / 8; i++) {
			W::store(&w[i], 0, Order::relaxed);
		}
	}
	static bool pin(obj::ObjectHeader& o, uint64_t gen, Pinned& out)
	{
		obj::PinResult got;
		while ((got = k().try_pin(o, gen)) == obj::PinResult::limit) {
		} // pins last one step
		if (got != obj::PinResult::pinned) {
			return false;
		}
		out = Pinned(&k(), &o, gen, 0, k().kind_of(o));
		return true;
	}

	// ---- What is derived ---------------------------------------------------------------------

	// A new object on the lease's list, pinned, with the one reference its handle will have, if
	// `admit` lets it in under the lease's lock.
	struct Welcome {
		Status operator()(LeaseSlot&) const { return Status::ok; }
	};
	template <class Slot, class Init, class Admit = Welcome>
	static Status make(uint32_t core, uint32_t owner, const Pinned& lease, uint8_t kind,
	                   bool console, Init&& init, Pinned& out, Admit&& admit = {})
	{
		KAOS_WORLD_ASSERT(W, lease.obj != nullptr);
		LeaseSlot& l = lease_of(*lease.obj);
		if (const Status s = k().add_ref(l.header); s != Status::ok) {
			return s;
		}
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		if (const Status s = k().make(
		        kind, owner,
		        [&](obj::ObjectHeader& h) {
			        zero<Slot>(h);
			        auto& slot = reinterpret_cast<Slot&>(h);
			        slot.link.lease = k().index_of(l.header);
			        slot.link.lease_gen = lease.gen;
			        init(slot);
		        },
		        0, P::koids(core), 1, o, gen);
		    s != Status::ok) {
			k().release_ref(l.header, lease.gen);
			return s;
		}
		KAOS_WORLD_ASSERT(W, o != nullptr);
		(void)pin(*o, gen, out); // nobody else can name it yet
		Status is = Status::revoked;
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			if (state(l) == LeaseState::Held) {
				is = admit(l);
			}
			if (is == Status::ok) {
				DerivedLink& d = link_of(*o);
				d.linked = d.counted = 1;
				d.next = l.derived_head;
				if (d.next != 0) {
					link_of(at_code(d.next)).prev = code_of(*o);
				}
				l.derived_head = code_of(*o);
				l.derived++;
				if (console && (l.flags & kLeaseConsole) == 0) {
					l.flags |= kLeaseConsole;
					P::console_yield(); // in this step: the lease cannot be Clear before it
				}
			}
		}
		if (is != Status::ok) {
			k().release_ref(*o, gen);
		}
		return is;
	}
	static Status give(const Pinned& made, uint32_t rights, obj::CapTable& into, uint64_t& h)
	{
		const Status s = k().install(into, *made.obj, made.gen, rights, false, h);
		if (s != Status::ok) {
			k().release_ref(*made.obj, made.gen);
		}
		return s;
	}
	static void unlink(obj::ObjectHeader& o)
	{
		DerivedLink& d = link_of(o);
		LeaseSlot& l = lease_at(d);
		const Guard g(&l.header.lock, obj::kRankObject);
		if (d.linked == 0) {
			return;
		}
		(d.prev != 0 ? link_of(at_code(d.prev)).next : l.derived_head) = d.next;
		if (d.next != 0) {
			link_of(at_code(d.next)).prev = d.prev;
		}
		d.linked = 0;
	}
	// The end of a derived object's teardown. Its slot, and its lease's, are there until it has
	// been taken off the count.
	static void derived_gone(obj::ObjectHeader& o)
	{
		const DerivedLink d = link_of(o);
		LeaseSlot& l = lease_at(d);
		if (d.counted == 0) {
			k().release_ref(l.header, d.lease_gen);
			return;
		}
		if (!kFlaws.sever_once) {
			sever_step(l);
		}
		k().release_ref(l.header, d.lease_gen); // it may die, but waits for the count
		Cleared c;
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			l.derived--;
			clear_if_over(l, c);
		}
		announce(c);
	}
	// Whether a derived object's end may be made in the caller's step: not if it has to go on with
	// a severing (see the top).
	static bool nothing_waits(obj::ObjectHeader& o)
	{
		const DerivedLink& d = link_of(o);
		if (d.counted == 0) {
			return true;
		}
		LeaseSlot& l = lease_at(d);
		const Guard g(&l.header.lock, obj::kRankObject);
		return state(l) != LeaseState::Severing || l.derived_head == 0;
	}

	// Under the lease's lock: one stream a device, and no more than can be listed.
	static Status enlist(LeaseSlot& l, obj::ObjectHeader& o)
	{
		StreamSlot& s = stream_of(o);
		for (Idx i = l.streams; i != 0; i = stream_at(i).next_stream) {
			if (stream_at(i).device_id == s.device_id) {
				return Status::busy;
			}
		}
		if (l.nstreams == kDirectMax) {
			return Status::limit;
		}
		l.nstreams++;
		s.next_stream = l.streams;
		l.streams = k().index_of(o);
		return Status::ok;
	}
	static StreamSlot& stream_at(Idx i) { return stream_of(k().header(kStream, i)); }
	static void stream_killed(obj::ObjectHeader& o)
	{
		LeaseSlot& l = lease_at(link_of(o));
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			for (Idx* at = &l.streams; *at != 0; at = &stream_at(*at).next_stream) {
				if (*at == k().index_of(o)) {
					*at = stream_of(o).next_stream;
					l.nstreams--;
					break;
				}
			}
		}
		unlink(o);
	}
	static bool stream_quiet(obj::ObjectHeader& o)
	{
		return stream_of(o).table == 0 && nothing_waits(o);
	}
	static bool stream_ends(obj::ObjectHeader& o)
	{
		if (!Attached::teardown_step(stream_of(o))) {
			return false;
		}
		P::stream_over(stream_of(o).device_id, Attached::coherent(stream_of(o)));
		derived_gone(o);
		return true;
	}
	static void begin(sched::ThreadSlot& t, sched::StepKind kind, const Pinned& stream, uint64_t id)
	{
		t.step_kind = kind;
		t.step_index = k().index_of(*stream.obj);
		t.step_gen = stream.gen;
		t.step_cursor = id;
	}
	static bool same(const sched::ThreadSlot& t, sched::StepKind kind, const Pinned& stream)
	{
		return t.step_kind == kind && t.step_index == k().index_of(*stream.obj) &&
		       t.step_gen == stream.gen;
	}

	static bool window_quiet(obj::ObjectHeader& o)
	{
		return Vm::window_unmapped(o) && nothing_waits(o);
	}
	static bool window_ends(obj::ObjectHeader& o)
	{
		if (!Vm::window_unmap_step(o)) {
			return false;
		}
		derived_gone(o);
		return true;
	}
	static void line_killed(obj::ObjectHeader& o)
	{
		LineObject& n = line_of(o);
		{
			const Guard g(&n.header.lock, obj::kRankObject);
			n.st |= kLineDying;
			if ((n.st & kLineBound) != 0) {
				P::line_kill(n.source);
			}
		}
		unlink(o);
	}
	static bool line_ends(obj::ObjectHeader& o)
	{
		const LineObject& n = line_of(o);
		Wait::source_ends(o);
		if ((n.st & kLineBound) != 0) {
			P::line_unbind(n.source);
		}
		derived_gone(o);
		return true;
	}

	// ---- Severing ----------------------------------------------------------------------------

	struct Cleared {
		bool now = false, console = false;
		typename Wait::Watchers to;
	};
	// Under the lease's lock.
	static void clear_if_over(LeaseSlot& l, Cleared& c)
	{
		if (state(l) == LeaseState::Severing &&
		    (kFlaws.clear_early ? l.derived_head == 0 : l.derived == 0)) {
			c.now = true;
			c.console = (l.flags & kLeaseConsole) != 0;
			Wait::watchers(l.header, kLease, c.to);
			set_state(l, LeaseState::Clear);
		}
	}
	static void announce(const Cleared& c)
	{
		if (c.console) {
			P::console_resume();
		}
		if (c.now) {
			Wait::post(c.to, KAOS_WS_CLEAR);
		}
	}
	// Begins it, once a lease; `why` is a kLease flag. The caller keeps the slot.
	static void sever(obj::ObjectHeader& o, uint8_t why, bool only_quiescing = false)
	{
		LeaseSlot& l = lease_of(o);
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			const LeaseState s = state(l);
			if (kFlaws.sever_twice
			        ? s == LeaseState::Clear
					: s >= LeaseState::Severing || (only_quiescing && s != LeaseState::Quiescing)) {
				return;
			}
			l.flags |= why;
			if (s == LeaseState::Quiescing) {
				S::ktimer_cancel(sched::TimerClass::Lease, l.header);
			}
			set_state(l, LeaseState::Severing);
		}
		sever_step(l);
		Cleared c; // if there was nothing: else its last teardown does it
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			clear_if_over(l, c);
		}
		announce(c);
	}
	// Destroys up to kStepUnits of what is left. The first that is dying already ends the step:
	// its own teardown goes on.
	static void sever_step(LeaseSlot& l)
	{
		for (uint32_t i = 0; i < obj::kStepUnits; i++) {
			obj::ObjectHeader* o = nullptr;
			uint64_t gen = 0;
			{
				const Guard g(&l.header.lock, obj::kRankObject);
				if (state(l) != LeaseState::Severing || l.derived_head == 0) {
					return;
				}
				o = &at_code(l.derived_head); // on the list, so in its slot
				const uint64_t s = W::load(&o->state, Order::relaxed);
				if ((s & obj::kDead) != 0) {
					return;
				}
				gen = obj::generation(s);
			}
			Pinned p;
			if (!pin(*o, gen, p)) {
				return;
			}
			k().destroy(*o, gen);
		}
	}
	static void deadline_passed(obj::ObjectHeader& o) { sever(o, kLeaseForced, true); }

	static bool lease_quiet(obj::ObjectHeader& o)
	{
		LeaseSlot& l = lease_of(o);
		const Guard g(&l.header.lock, obj::kRankObject);
		return l.derived == 0;
	}
	// Destroyed with things still derived from it, it waits for their ends.
	static bool lease_ends(obj::ObjectHeader& o)
	{
		if (!lease_quiet(o)) {
			return false;
		}
		Wait::source_ends(o);
		return true;
	}
};

} // namespace kaos::core::hw
