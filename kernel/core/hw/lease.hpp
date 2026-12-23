// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Leases, windows, lines, streams and traps (LLD-02.6 §4.1-§4.8, §4.11, §4.12).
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
// THE TREE (§4.2). A lease can be divided: a CHILD has a spec, some of what its parent covers,
// which is not the parent's to use until the child is Clear. A lease with children leaves its end
// to the work queue (work.hpp): they are asked, or severed, first, and what is derived from it goes
// when the last of them is Clear. A TEMPLATE (§4.10) is a lease that nobody holds, to make a part's
// claims from; it ends as soon as it is asked and has no claim.
//
// QUARANTINE (§4.8). A stream that ends without its driver having said that the device is quiet
// leaves its frames on loan, and a record of them, until a stop of the device is proved.
//
// Locks: G (graph.hpp), then one object's, both a lease's and a derived object's being rank 40. The
// tree is written under both. Nothing is destroyed, released or posted under a lock.
#pragma once

#include "../intc/intc.hpp"
#include "../vm/vm.hpp"
#include "../wait/wait.hpp"
#include "graph.hpp"
#include "slots.hpp"
#include "spec.hpp"
#include "stream.hpp"
#include "work.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/structs.h>

namespace kaos::core::hw {

// Pa: physical bytes from `pa`.
template <class P>
concept HwPlatform = wait::WaitPlatform<P> && vm::VmPlatform<P> &&
                     requires(uint64_t pa, uint32_t s, uint64_t& gen, uint32_t& core,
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
	                     // A test has the caches not see it, whatever its spec says.
	                     { P::stream_hidden(gen) } -> std::same_as<bool>;
	                     // Its last attachment is over: for a test's record of the handovers.
	                     { P::stream_over(gen, true) } -> std::same_as<void>;
	                     // Resets the machine or turns it off; returns only if the firmware
	                     // refuses.
	                     { P::system_reset_works() } -> std::same_as<bool>;
	                     { P::system_reset(s) } -> std::same_as<void>;
	                     { P::clock_set(gen, gen) } -> std::same_as<void>;
	                     // The controller's side of a line (LLD-01.4 §5.2).
	                     { P::line_bind(s, s, gen, core) } -> std::same_as<intc::Status>;
	                     { P::msi_bind(s, s, gen, core, core, gen) } -> std::same_as<intc::Status>;
	                     { P::line_ack(s, true) } -> std::same_as<void>;
	                     { P::line_mask(s) } -> std::same_as<void>;
	                     { P::line_open(s) } -> std::same_as<void>;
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
	bool parent_first = false;  // a lease is Clear whatever its children are
	bool reach_widened = false; // a division does not look at its reach
	bool unlisted = false;      // a stream is made though the list of the unconfined is full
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
#ifdef KAOS_HW_FLAW_PARENT_FIRST
		f.parent_first = true;
#endif
#ifdef KAOS_HW_FLAW_REACH_WIDENED
		f.reach_widened = true;
#endif
#ifdef KAOS_HW_FLAW_UNLISTED
		f.unlisted = true;
#endif
#ifdef KAOS_HW_FLAW_FIRE_UNPINNED
		f.fire_unpinned = true;
#endif
		return f;
	}
}

template <class P, class S> class Supply; // supply.hpp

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
		Graph<W>::reset();
		Work::list = {};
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
		K::ops[kPart] = {
		    .on_kill = [](obj::ObjectHeader& o) { force(lease_slot(part_of(o).tmpl)); },
		    .teardown_small = [](obj::ObjectHeader&) { return true; },
		    .teardown_step =
		        [](obj::ObjectHeader& o) {
			        const PartSlot& x = part_of(o);
			        k().release_ref(lease_slot(x.tmpl).header, x.tmpl_gen);
			        return true;
		        }};
		Supply<P, S>::init();
		S::register_work({.pending = Work::pending, .run_one = work});
		S::register_timer(sched::TimerClass::Moderate,
		                  {.kind = kLine,
		                   .node = [](obj::ObjectHeader& o) { return &line_of(o).timer; },
		                   .expire = moderated});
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
		if ((flags & ~uint64_t{KAOS_LEASE_WINDOW_WC}) != 0 || pages == 0 ||
		    pages > kWindowPagesMax || phys % mem::kPageSize != 0 || phys >= kPhysEnd ||
		    pages > (kPhysEnd - phys) / mem::kPageSize) {
			return KAOS_INVALID;
		}
		if (flags != 0 && !P::svpbmt()) {
			return KAOS_UNSUPPORTED;
		}
		const LeaseSlot& from = lease_of(*lease.obj);
		if (state(from) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		const uint64_t bytes = pages * mem::kPageSize;
		if (!is_root(from) && !covers_mmio(from.spec, phys, pages)) {
			return KAOS_OUT_OF_RANGE;
		}
		if (!P::window_allowed(phys, bytes)) {
			return KAOS_NO_RIGHTS;
		}
		Pinned made;
		if (const uint32_t s = make<WindowSlot>(
		        core, owner, lease, kWindow, P::console_covers(phys, bytes),
		        [&](WindowSlot& w) {
			        w.phys = phys;
			        w.pages = pages;
			        w.attr =
			            uint8_t(flags != 0 ? vm::sv::Attr::WriteCombine : vm::sv::Attr::Device);
		        },
		        made,
		        [&](LeaseSlot& l) {
			        return given(
			            l, [&](const kaos_lease_spec& s) { return meets_mmio(s, phys, pages); });
		        });
		    s != KAOS_OK) {
			return s;
		}
		return uint32_t(give(made, kWindowRights, into, h));
	}

	static uint32_t line(uint32_t core, uint32_t owner, const Pinned& lease, uint64_t source,
	                     obj::CapTable& into, uint64_t& h)
	{
		if (source == 0 || source > ~uint32_t{0}) {
			return KAOS_INVALID;
		}
		const LeaseSlot& from = lease_of(*lease.obj);
		const auto s32 = uint32_t(source);
		if (!is_root(from) && !covers_wires(from.spec, s32, 1)) {
			return KAOS_OUT_OF_RANGE;
		}
		Pinned made;
		if (const uint32_t s = make<LineObject>(
		        core, owner, lease, kLine, false, [&](LineObject& n) { n.source = s32; }, made,
		        [&](LeaseSlot& l) {
			        return given(l,
					             [&](const kaos_lease_spec& c) { return meets_wires(c, s32, 1); });
		        });
		    s != KAOS_OK) {
			return s;
		}
		return bound(made, into, h, [&](LineObject& n) {
			uint32_t to = 0;
			const intc::Status b = P::line_bind(n.source, k().index_of(n.header), made.gen, to);
			n.core = uint16_t(to);
			return b;
		});
	}
	// A line that its device fires by writing `data` to `address` (§4.5.4).
	static uint32_t msi(uint32_t core, uint32_t owner, const Pinned& lease, uint64_t target,
	                    obj::CapTable& into, uint64_t& h, uint64_t& address, uint64_t& data)
	{
		if (target != KAOS_LEASE_MSI_THIS_CORE && target >= KAOS_MAX_CORES) {
			return KAOS_INVALID;
		}
		Pinned made;
		if (const uint32_t s = make<LineObject>(
		        core, owner, lease, kLine, false, [](LineObject& n) { n.st = kLineMsi; }, made,
		        [](LeaseSlot& l) {
			        if (!is_root(l) && messages(l) >= l.spec.msi) {
				        return uint32_t{KAOS_LIMIT};
			        }
			        l.msi_used++;
			        return uint32_t{KAOS_OK};
		        });
		    s != KAOS_OK) {
			return s;
		}
		return bound(made, into, h, [&](LineObject& n) {
			uint32_t to = target == KAOS_LEASE_MSI_THIS_CORE ? core : uint32_t(target), source = 0;
			const intc::Status b =
			    P::msi_bind(to, k().index_of(n.header), made.gen, to, source, address);
			n.core = uint16_t(to);
			n.source = source;
			data = source & 0x7FF;
			return b == intc::Status::limit ? intc::Status::busy : b;
		});
	}

	static uint32_t stream(uint32_t core, uint32_t owner, const Pinned& lease, uint64_t device_id,
	                       obj::CapTable& into, uint64_t& h)
	{
		const LeaseSlot& from = lease_of(*lease.obj);
		Reach reach{};
		uint32_t flags = kStreamDirect;
		if (is_root(from)) {
			flags |= P::stream_facts(device_id, reach) ? 0u : kStreamNoncoherent;
		} else {
			const kaos_dma_id* const d = dma_of(from.spec, device_id);
			if (d == nullptr) {
				return KAOS_OUT_OF_RANGE;
			}
			reach = {.nwin = d->nwin, .reserved = 0, .win = {d->win[0], d->win[1]}};
			flags |= (d->flags & KAOS_DMA_COHERENT) != 0 ? 0u : kStreamNoncoherent;
			flags |= (d->flags & KAOS_DMA_OWN_MMU) != 0 ? uint32_t{kStreamOwnMmu} : 0u;
		}
		flags |= P::stream_hidden(device_id) ? uint32_t{kStreamNoncoherent} : 0u;
		if ((lease.rights & KAOS_RIGHT_DMA_DIRECT) == 0) {
			return KAOS_NO_RIGHTS; // K.49
		}
		const uint32_t slot = direct_take();
		if (slot == kDirectMax && !kFlaws.unlisted) {
			return KAOS_LIMIT;
		}
		Pinned made;
		if (const uint32_t s = make<StreamSlot>(
		        core, owner, lease, kStream, false,
		        [&](StreamSlot& x) {
			        x.device_id = device_id;
			        x.reach = reach;
			        x.flags = uint16_t(flags);
			        x.direct_slot = slot;
		        },
		        made, [&](LeaseSlot& l) { return enlist(l, *made.obj); });
		    s != KAOS_OK) {
			direct_set(slot, 0);
			return s;
		}
		direct_set(slot, k().index_of(*made.obj)); // pinned, so its end is still to come
		return uint32_t(give(made, kStreamRights, into, h));
	}

	// ---- Traps (§4.11) -----------------------------------------------------------------------

	static constexpr uint32_t kTrapRights =
	    uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_CALL;

	static uint32_t trap(uint32_t core, uint32_t owner, const Pinned& lease, uint64_t mask,
	                     obj::CapTable& into, uint64_t& h)
	{
		if (mask >= kTrapFns) {
			return KAOS_INVALID;
		}
		if ((mask >> KAOS_TRAP_FN_FW_REG & 1) != 0) {
			return KAOS_UNSUPPORTED; // Q-01.2
		}
		const LeaseSlot& from = lease_of(*lease.obj);
		if (!is_root(from) && (mask & ~uint64_t{from.spec.trap_mask}) != 0) {
			return KAOS_NO_RIGHTS;
		}
		Pinned made;
		if (const uint32_t s = make<TrapSlot>(
		        core, owner, lease, kTrap, false, [&](TrapSlot& x) { x.mask = uint32_t(mask); },
		        made);
		    s != KAOS_OK) {
			return s;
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
			if (!Attached::coherent(s) && crucible::cache::facts().cbom_block == 0 &&
			    vm::memory_of(*memory.obj).attr == 0) {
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
			P::line_ack(n.source, true);
		}
		const Guard g(&n.header.lock, obj::kRankObject);
		n.st &= uint8_t(~unsigned{kLineDelivered});
		if constexpr (!kFlaws.ack_unmasks) {
			if (n.moderate_ns != 0 && (n.st & (uint32_t{kLineHeld} | kLineDying)) == 0) {
				const uint64_t due = n.last_ns + n.moderate_ns;
				if (P::now_ns() < due) {
					n.st |= kLineHeld;
					S::ktimer_arm(sched::TimerClass::Moderate, n.header, due);
				}
			}
			P::line_ack(n.source, (n.st & kClosed) == 0); // nothing, unless it had fired
		}
		return KAOS_OK;
	}
	// §4.5.4. A masked line's holder polls its device; one that was on its way when it was masked
	// may still come.
	static uint32_t line_mask(const Pinned& line, uint64_t on)
	{
		LineObject& n = line_of(*line.obj);
		if (on > 1) {
			return KAOS_INVALID;
		}
		if (state(lease_at(n.link)) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		const Guard g(&n.header.lock, obj::kRankObject);
		if ((n.st & kLineDying) != 0) {
			return KAOS_REVOKED;
		}
		if (on != 0) {
			n.st |= kLinePolled;
			P::line_mask(n.source);
		} else {
			n.st &= uint8_t(~unsigned{kLinePolled});
			open(n);
		}
		return KAOS_OK;
	}
	// From the next ACK on.
	static uint32_t line_moderate(const Pinned& line, uint64_t ns)
	{
		LineObject& n = line_of(*line.obj);
		if (ns > kModerateMaxNs) {
			return KAOS_INVALID;
		}
		if (state(lease_at(n.link)) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		const Guard g(&n.header.lock, obj::kRankObject);
		n.moderate_ns = uint32_t(ns);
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
		if (flags == 0 && ask(l, P::now_ns() + P::lease_quiesce_ns())) {
			return KAOS_BUSY;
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
		if (!is_below(d.lease, d.lease_gen, *lease.obj, lease.gen)) {
			return KAOS_INVALID;
		}
		k().destroy(*what.obj, what.gen);
		return KAOS_OK;
	}

	// ---- The tree (§4.2, §4.10) --------------------------------------------------------------

	// A child of `parent`, which must be in the state `from`: pinned, with one reference, and no
	// handle.
	static uint32_t child(uint32_t core, uint32_t owner, const Pinned& parent, LeaseState from,
	                      const kaos_lease_spec& spec, LeaseState as, Pinned& out)
	{
		LeaseSlot& p = lease_of(*parent.obj);
		if (!is_root(p) ? !inside(spec, p.spec) : !root_covers(spec)) {
			return KAOS_OUT_OF_RANGE;
		}
		if (const Status s = k().add_ref(p.header); s != Status::ok) {
			return uint32_t(s);
		}
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		if (const Status s = k().make(
		        kLease, owner,
		        [&](obj::ObjectHeader& h) {
			        zero<LeaseSlot>(h);
			        lease_of(h).state = uint8_t(as);
			        lease_of(h).flags = as == LeaseState::Minted ? kLeaseTemplate : uint8_t(0);
			        lease_of(h).spec = spec;
		        },
		        as == LeaseState::Held ? kLeaseRights : 0, P::koids(core), 1, o, gen);
		    s != Status::ok) {
			k().release_ref(p.header, parent.gen);
			return uint32_t(s);
		}
		KAOS_WORLD_ASSERT(W, o != nullptr);
		(void)pin(*o, gen, out); // nobody else can name it yet
		LeaseSlot& l = lease_of(*o);
		uint32_t is = KAOS_OK;
		{
			const GraphGuard graph;
			const Guard g(&p.header.lock, obj::kRankObject);
			is = state(p) != from ? uint32_t{KAOS_REVOKED} : admits(p, spec);
			if (is == KAOS_OK) {
				l.parent = k().index_of(p.header);
				l.parent_gen = parent.gen;
				l.depth = uint8_t(p.depth + 1);
				for (uint32_t i = 0; i < hwlife::kLeaseSupplies; i++) {
					l.supply_koid[i] = p.supply_koid[i];
				}
				l.next_sibling = p.first_child;
				if (l.next_sibling != 0) {
					lease_slot(l.next_sibling).prev_sibling = k().index_of(*o);
				}
				p.first_child = k().index_of(*o);
				p.children++;
				if ((spec.flags & KAOS_LEASE_SPEC_PINNED) != 0) {
					pin_up(l);
				}
			}
		}
		if (is != KAOS_OK) {
			k().release_ref(p.header, parent.gen);
			k().release_ref(*o, gen);
		}
		return is;
	}
	static uint32_t divide(uint32_t core, uint32_t owner, const Pinned& lease,
	                       const kaos_lease_spec& spec, uint64_t flags, obj::CapTable& into,
	                       uint64_t& h)
	{
		if (flags >> 2 != 0 || !spec_valid(spec)) {
			return KAOS_INVALID;
		}
		Pinned made;
		if (const uint32_t s =
		        child(core, owner, lease, LeaseState::Held, spec, LeaseState::Held, made);
		    s != KAOS_OK) {
			return s;
		}
		return uint32_t(give(made, KAOS_RIGHTS_COMMON | passed(flags, lease.rights), into, h));
	}
	// DIVIDE's and PART_OFFER's flags: what the child's handle has of the parent's.
	static uint32_t passed(uint64_t flags, uint32_t rights)
	{
		return rights &
		       (((flags & KAOS_LEASE_DIVIDE_PASS_DMA_DIRECT) != 0 ? uint32_t{KAOS_RIGHT_DMA_DIRECT}
		                                                          : 0u) |
		        ((flags & KAOS_LEASE_DIVIDE_PASS_DIVIDE) != 0 ? uint32_t{KAOS_RIGHT_DIVIDE} : 0u));
	}
	// PLATFORM: whose the framebuffer is.
	static bool covers(const Pinned& lease, uint64_t phys, uint64_t bytes)
	{
		const LeaseSlot& l = lease_of(*lease.obj);
		return is_root(l) ||
		       (bytes != 0 &&
		        covers_mmio(l.spec, phys / mem::kPageSize * mem::kPageSize,
		                    (phys % mem::kPageSize + bytes + mem::kPageSize - 1) / mem::kPageSize));
	}

	// Asks its holder to end it by then. False: it has been asked, or more.
	static bool ask(LeaseSlot& l, uint64_t deadline_ns)
	{
		typename Wait::Watchers to;
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			if (state(l) > LeaseState::Held) {
				return false;
			}
			set_state(l, LeaseState::Quiescing);
			l.deadline_ns = deadline_ns;
			S::ktimer_arm(sched::TimerClass::Lease, l.header, deadline_ns);
			Wait::watchers(l.header, kLease, to);
			if (l.children != 0 || (l.flags & kLeaseTemplate) != 0) {
				Work::push(l.header);
			}
		}
		Wait::post(to, KAOS_WS_QUIESCING);
		return true;
	}
	static void force(LeaseSlot& l) { sever(l.header, kLeaseForced); }

	// A template with its supplies, and what hands out its claims.
	static constexpr uint32_t kPartRights =
	    uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_DESTROY | KAOS_RIGHT_INSPECT | KAOS_RIGHT_CLAIM;
	static uint32_t part_offer(uint32_t core, uint32_t owner, const Pinned& lease,
	                           const kaos_lease_spec& spec, const Pinned* supplies, uint32_t n,
	                           uint64_t flags, obj::CapTable& into, uint64_t& h)
	{
		if (flags >> 2 != 0 || !spec_valid(spec)) {
			return KAOS_INVALID;
		}
		Pinned tmpl;
		uint32_t s = child(core, owner, lease, LeaseState::Held, spec, LeaseState::Minted, tmpl);
		if (s != KAOS_OK) {
			return s;
		}
		for (uint32_t i = 0; i < n && s == KAOS_OK; i++) {
			s = Supply<P, S>::bind(core, owner, supplies[i], tmpl);
		}
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		if (s == KAOS_OK) {
			s = uint32_t(k().make(
			    kPart, owner,
			    [&](obj::ObjectHeader& x) {
				    zero<PartSlot>(x);
				    part_of(x).tmpl = k().index_of(*tmpl.obj);
				    part_of(x).tmpl_gen = tmpl.gen;
				    part_of(x).pass = passed(flags, lease.rights);
			    },
			    0, P::koids(core), 1, o, gen));
		}
		if (s != KAOS_OK) {
			k().release_ref(*tmpl.obj, tmpl.gen);
			return s;
		}
		KAOS_WORLD_ASSERT(W, o != nullptr);
		Pinned made;
		(void)pin(*o, gen, made);
		return uint32_t(give(made, kPartRights, into, h));
	}
	static uint32_t part_claim(uint32_t core, uint32_t owner, const Pinned& part,
	                           obj::CapTable& into, uint64_t& h)
	{
		PartSlot& x = part_of(*part.obj);
		Pinned tmpl, made;
		if (!pin(lease_slot(x.tmpl).header, x.tmpl_gen, tmpl)) {
			return KAOS_REVOKED;
		}
		if (const uint32_t s = child(core, owner, tmpl, LeaseState::Minted,
		                             lease_of(*tmpl.obj).spec, LeaseState::Held, made);
		    s != KAOS_OK) {
			return s;
		}
		(void)W::fetch_add(&x.claims, 1, Order::relaxed);
		return uint32_t(give(made, KAOS_RIGHTS_COMMON | x.pass, into, h));
	}

	// The work queue's next item, or frames that a stop has freed. False: there was nothing.
	static bool work()
	{
		if (release_step()) {
			return true;
		}
		obj::ObjectHeader* const o = Work::take();
		if (o == nullptr) {
			return false;
		}
		hwlife::Until until{.token = Work::token()};
		const hwlife::Went went =
		    k().kind_of(*o) == kLease ? work_step(*o) : Supply<P, S>::work_step(*o, until);
		if (Work::done(*o, went, until.token)) {
			k().reclaim_again(*o);
		}
		return true;
	}

	// The part of a lease's end that is the work queue's: its children go before it, one a step.
	static hwlife::Went work_step(obj::ObjectHeader& o)
	{
		LeaseSlot& l = lease_of(o);
		const LeaseState s = state(l);
		if (s != LeaseState::Quiescing && s != LeaseState::Severing) {
			return hwlife::Went::Over;
		}
		Pinned c;
		bool some = false;
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			some = l.children != 0;
			for (Idx i = l.first_child; i != 0 && c.obj == nullptr;
			     i = lease_slot(i).next_sibling) {
				obj::ObjectHeader& h = lease_slot(i).header;
				if (state(lease_slot(i)) <
				    (s == LeaseState::Severing ? s : LeaseState::Quiescing)) {
					// One that is dying already severs itself.
					(void)pin(h, obj::generation(W::load(&h.state, Order::relaxed)), c);
				}
			}
		}
		if (c.obj != nullptr) {
			if (s == LeaseState::Severing) {
				force(lease_of(*c.obj));
			} else {
				(void)ask(lease_of(*c.obj), l.deadline_ns);
			}
			return hwlife::Went::On;
		}
		if (some) {
			return hwlife::Went::Over; // the last of them, as it leaves, has it go on
		}
		if (s == LeaseState::Quiescing) {
			if ((l.flags & kLeaseTemplate) != 0) {
				sever(o, kLeaseDone);
			}
			return hwlife::Went::Over;
		}
		sever_step(l);
		Cleared cleared;
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			clear_if_over(l, cleared);
		}
		announce(l, cleared);
		return hwlife::Went::Over;
	}

	// ---- The unconfined and the dead (§4.6, §4.8) --------------------------------------------

	static uint32_t stop_begin(const Pinned& lease, uint64_t device_id, uint64_t& token)
	{
		if (const uint32_t s = may_stop(lease, device_id); s != KAOS_OK) {
			return s;
		}
		token = Quarantine::begin(Graph<W>::ledger(), device(device_id));
		return KAOS_OK;
	}
	static uint32_t stop_proved(const Pinned& lease, uint64_t device_id, uint64_t token,
	                            uint64_t& pages)
	{
		if (const uint32_t s = may_stop(lease, device_id); s != KAOS_OK) {
			return s;
		}
		pages = proved(device(device_id), token);
		return KAOS_OK;
	}
	// The frames that a stop frees are the work queue's to give back.
	static uint64_t proved(const hwlife::Stopped& what, uint64_t token)
	{
		uint64_t pages = 0;
		uint32_t at = 0;
		hwlife::QRecord r{};
		while (Quarantine::proved(Graph<W>::ledger(), what, token, at, r)) {
			pages += r.pages;
			Work::prove(uint32_t(r.table), Attached::table_at(mem::Pfn(r.table)).next);
		}
		return pages;
	}
	// One step of that. False: there was nothing to do.
	static bool release_step()
	{
		const uint32_t t =
		    Work::take_proved([](uint32_t p) { return Attached::table_at(mem::Pfn(p)).next; });
		if (t == 0) {
			return false;
		}
		if (!Attached::release_step(mem::Pfn(t))) {
			Work::prove(t, Attached::table_at(mem::Pfn(t)).next);
		}
		return true;
	}

	// UNCONFINED, from the `at`-th place of the list on: up to `max` entries.
	static constexpr uint32_t kUnconfinedPlaces = kDirectMax + kQuarantineMax;
	static uint32_t unconfined(uint32_t& at, kaos_unconfined* out, uint32_t max)
	{
		const GraphGuard g;
		uint32_t n = 0;
		for (; at < kUnconfinedPlaces && n < max; at++) {
			if (at < kDirectMax) {
				const Idx i = Graph<W>::state.direct[at];
				if (i == 0 || i == kDirectTaken) {
					continue;
				}
				const StreamSlot& s = stream_at(i);
				out[n++] = {.device_id = s.device_id,
				            .stream_koid = koid_of(s.header),
				            .lease_koid = koid_of(lease_at(s.link).header),
				            .domain_koid = owner_koid(lease_at(s.link).header),
				            .pages = W::load(&s.pages_loaned, Order::relaxed),
				            .flags = unconfined_flags(s),
				            .reserved = 0};
				continue;
			}
			const hwlife::QRecord& r = Graph<W>::state.records[at - kDirectMax];
			if (W::load(&r.used, Order::relaxed) != 0) {
				out[n++] = {.device_id = r.device_id,
				            .stream_koid = 0,
				            .lease_koid = r.lease_koid,
				            .domain_koid = r.domain_koid,
				            .pages = r.pages,
				            .flags = KAOS_UNCONFINED_QUARANTINED,
				            .reserved = 0};
			}
		}
		return n;
	}
	static uint64_t lost_pages() { return Graph<W>::lost_pages(); }

	static LeaseSlot& lease_slot(Idx i) { return lease_of(k().header(kLease, i)); }
	static bool is_root(const LeaseSlot& l) { return (l.flags & kLeaseRoot) != 0; }

  private:
	using Guard = obj::TicketGuard<W>;
	using GraphGuard = hwlife::Graph<GraphWorld<W>>;
	using Quarantine = hwlife::Quarantine<GraphWorld<W>>;
	using Work = hw::Work<P>;
	template <class, class> friend class Supply;
	static constexpr uint8_t kClosed = kLinePolled | kLineHeld;
	static constexpr HwFlaws kFlaws = hw_flaws_of<W>();
	static constexpr uint8_t kLease = uint8_t(obj::Kind::lease),
	                         kWindow = uint8_t(obj::Kind::window), kLine = uint8_t(obj::Kind::line),
	                         kStream = uint8_t(obj::Kind::stream), kTrap = uint8_t(obj::Kind::trap),
	                         kPart = uint8_t(obj::Kind::part);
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
		uint32_t operator()(LeaseSlot&) const { return KAOS_OK; }
	};
	template <class Slot, class Init, class Admit = Welcome>
	static uint32_t make(uint32_t core, uint32_t owner, const Pinned& lease, uint8_t kind,
	                     bool console, Init&& init, Pinned& out, Admit&& admit = {})
	{
		KAOS_WORLD_ASSERT(W, lease.obj != nullptr);
		LeaseSlot& l = lease_of(*lease.obj);
		if (const Status s = k().add_ref(l.header); s != Status::ok) {
			return uint32_t(s);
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
			return uint32_t(s);
		}
		KAOS_WORLD_ASSERT(W, o != nullptr);
		(void)pin(*o, gen, out); // nobody else can name it yet
		uint32_t is = KAOS_REVOKED;
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			if (state(l) == LeaseState::Held) {
				is = l.derived == kLeaseDerived ? uint32_t{KAOS_LIMIT} : admit(l);
			}
			if (is == KAOS_OK) {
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
		if (is != KAOS_OK) {
			k().release_ref(*o, gen);
		}
		return is;
	}
	// A new line's source, and its handle. `bind(line)`, under the line's lock, is the
	// controller's.
	template <class Bind>
	static uint32_t bound(const Pinned& made, obj::CapTable& into, uint64_t& h, Bind&& bind)
	{
		LineObject& n = line_of(*made.obj);
		uint32_t s = KAOS_REVOKED; // the lease was severed as it was made
		{
			const Guard g(&n.header.lock, obj::kRankObject);
			if ((n.st & kLineDying) == 0) {
				switch (bind(n)) {
				case intc::Status::ok:
					s = KAOS_OK;
					n.st |= kLineBound;
					break;
				case intc::Status::busy:
					s = (n.st & kLineMsi) != 0 ? KAOS_NO_MEMORY : KAOS_BUSY;
					break;
				case intc::Status::limit:
					s = KAOS_LIMIT;
					break;
				case intc::Status::unsupported:
					s = KAOS_UNSUPPORTED;
					break;
				default:
					s = KAOS_INVALID;
				}
			}
		}
		if (s != KAOS_OK) {
			k().release_ref(n.header, made.gen);
			return s;
		}
		return uint32_t(give(made, kLineRights, into, h));
	}
	static void open(LineObject& n)
	{
		if ((n.st & (uint32_t{kClosed} | kLineDelivered | kLineDying)) == 0) {
			P::line_open(n.source);
		}
	}
	static void moderated(obj::ObjectHeader& o)
	{
		LineObject& n = line_of(o);
		const Guard g(&n.header.lock, obj::kRankObject);
		n.st &= uint8_t(~unsigned{kLineHeld});
		open(n);
	}
	// CONFLICT: some of it is a child's. Under the lease's lock.
	template <class Meets> static uint32_t given(LeaseSlot& l, Meets&& meets)
	{
		for (Idx i = l.first_child; i != 0; i = lease_slot(i).next_sibling) {
			if (meets(lease_slot(i).spec)) {
				return KAOS_CONFLICT;
			}
		}
		return KAOS_OK;
	}
	// The message interrupts it has made and given away. Under its lock.
	static uint32_t messages(const LeaseSlot& l)
	{
		uint32_t n = l.msi_used;
		for (Idx i = l.first_child; i != 0; i = lease_slot(i).next_sibling) {
			n += lease_slot(i).spec.msi;
		}
		return n;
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
			if (k().kind_of(o) == kLine && (line_of(o).st & kLineMsi) != 0) {
				l.msi_used--;
			}
			clear_if_over(l, c);
		}
		announce(l, c);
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
	static uint32_t enlist(LeaseSlot& l, obj::ObjectHeader& o)
	{
		StreamSlot& s = stream_of(o);
		if (const uint32_t r = given(
		        l, [&](const kaos_lease_spec& c) { return dma_of(c, s.device_id) != nullptr; });
		    r != KAOS_OK) {
			return r;
		}
		for (Idx i = l.streams; i != 0; i = stream_at(i).next_stream) {
			if (stream_at(i).device_id == s.device_id) {
				return KAOS_BUSY;
			}
		}
		l.nstreams++;
		s.next_stream = l.streams;
		l.streams = k().index_of(o);
		return KAOS_OK;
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
		StreamSlot& s = stream_of(o);
		if ((s.flags & kStreamJudged) == 0) {
			s.flags |= kStreamJudged;
			// With nothing attached the device has no address to write to.
			if (Attached::holds_any(s) && Quarantine::died(s.decide)) {
				s.flags |= kStreamLost;
			}
		}
		if ((s.flags & kStreamLost) == 0) {
			if (!Attached::teardown_step(s)) {
				return false;
			}
			direct_set(s.direct_slot, 0);
		} else {
			uint64_t pages = 0;
			if (!Attached::orphan_step(s, pages)) {
				return false;
			}
			quarantine(s, pages);
		}
		P::stream_over(s.device_id, Attached::coherent(s));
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
			if ((n.st & kLineHeld) != 0) {
				S::ktimer_cancel(sched::TimerClass::Moderate, n.header);
			}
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

	// ---- The tree ----------------------------------------------------------------------------

	// Under G: no supply can end `l`, nor what it is divided from. That lasts: a foreign processor
	// runs on when its lease is over.
	static void pin_up(LeaseSlot& l)
	{
		for (LeaseSlot* at = &l;; at = &lease_slot(at->parent)) {
			W::store32(&at->pinned, 1, Order::relaxed);
			if (at->parent_gen == 0) {
				return;
			}
		}
	}

	static bool inside(const kaos_lease_spec& s, const kaos_lease_spec& of)
	{
		if (kFlaws.reach_widened) {
			kaos_lease_spec same = s;
			for (kaos_dma_id& d : same.dma) {
				d.nwin = of.dma[0].nwin;
				d.win[0] = of.dma[0].win[0];
				d.win[1] = of.dma[0].win[1];
			}
			return spec_inside(same, of);
		}
		return spec_inside(s, of);
	}
	static bool root_covers(const kaos_lease_spec& s)
	{
		for (const kaos_range& r : s.mmio) {
			if (r.pages != 0 && !P::window_allowed(r.base, r.pages * mem::kPageSize)) {
				return false;
			}
		}
		return true;
	}
	// Under G and the lease's lock: whether a child may have `spec`.
	static uint32_t admits(LeaseSlot& l, const kaos_lease_spec& spec)
	{
		if ((l.flags & kLeaseTemplate) != 0) {
			return l.children != 0 ? KAOS_BUSY : KAOS_OK; // the last claim is not Clear
		}
		if (l.children == kLeaseChildren || l.depth >= kLeaseDepth) {
			return KAOS_LIMIT;
		}
		if (const uint32_t s =
		        given(l, [&](const kaos_lease_spec& c) { return specs_meet(spec, c); });
		    s != KAOS_OK) {
			return s;
		}
		for (uint32_t c = l.derived_head; c != 0; c = link_of(at_code(c)).next) {
			if (uses(at_code(c), spec)) {
				return KAOS_CONFLICT;
			}
		}
		return is_root(l) || messages(l) + spec.msi <= l.spec.msi ? KAOS_OK : KAOS_OUT_OF_RANGE;
	}
	static bool uses(obj::ObjectHeader& o, const kaos_lease_spec& spec)
	{
		switch (k().kind_of(o)) {
		case kWindow:
			return meets_mmio(spec, window_of(o).phys, window_of(o).pages);
		case kLine:
			return meets_wires(spec, line_of(o).source, 1);
		case kStream:
			return dma_of(spec, stream_of(o).device_id) != nullptr;
		default:
			return false;
		}
	}
	// A lease that is over leaves its parent, and what it covered is the parent's again. With this
	// it is Clear, so that the parent is not before it.
	static void leave(LeaseSlot& l)
	{
		const GraphGuard graph;
		LeaseSlot& p = lease_slot(l.parent);
		const Guard g(&p.header.lock, obj::kRankObject);
		l.parent_gen = 0;
		set_state(l, LeaseState::Clear);
		(l.prev_sibling != 0 ? lease_slot(l.prev_sibling).next_sibling : p.first_child) =
		    l.next_sibling;
		if (l.next_sibling != 0) {
			lease_slot(l.next_sibling).prev_sibling = l.prev_sibling;
		}
		l.next_sibling = l.prev_sibling = 0;
		p.children--;
		if (p.children == 0 && state(p) >= LeaseState::Quiescing) {
			Work::push(p.header);
		}
	}
	// Whether the lease (i, gen) is `top` or below it. What is derived from it keeps its slot; but
	// for a lease that has left the tree that is all there is to say.
	static bool is_below(Idx i, uint64_t gen, obj::ObjectHeader& top, uint64_t top_gen)
	{
		const GraphGuard g;
		while (i != k().index_of(top) || gen != top_gen) {
			const LeaseSlot& l = lease_slot(i);
			if (l.parent_gen == 0) {
				return false;
			}
			i = l.parent;
			gen = l.parent_gen;
		}
		return true;
	}

	// ---- The unconfined and the dead ---------------------------------------------------------

	static hwlife::Stopped device(uint64_t id) { return {hwlife::Stopped::By::Device, id}; }
	static uint32_t may_stop(const Pinned& lease, uint64_t device_id)
	{
		const LeaseSlot& l = lease_of(*lease.obj);
		if (state(l) != LeaseState::Held) {
			return KAOS_REVOKED;
		}
		return is_root(l) || dma_of(l.spec, device_id) != nullptr ? KAOS_OK : KAOS_OUT_OF_RANGE;
	}
	static uint32_t direct_take()
	{
		const GraphGuard g;
		uint32_t i = 0;
		while (i < kDirectMax && Graph<W>::state.direct[i] != 0) {
			i++;
		}
		if (i < kDirectMax) {
			Graph<W>::state.direct[i] = kDirectTaken;
		}
		return i;
	}
	static void direct_set(uint32_t slot, Idx stream)
	{
		const GraphGuard g;
		if (slot < kDirectMax) {
			Graph<W>::state.direct[slot] = stream;
		}
	}
	static uint64_t koid_of(const obj::ObjectHeader& o) { return W::load(&o.koid, Order::relaxed); }
	static uint64_t owner_koid(const obj::ObjectHeader& o)
	{
		const uint32_t d = W::load32(&o.owner, Order::relaxed);
		return d != 0 ? koid_of(k().header(uint8_t(obj::Kind::domain), d)) : 0;
	}
	static uint32_t unconfined_flags(const StreamSlot& s)
	{
		return ((s.flags & kStreamNoncoherent) != 0 ? uint32_t{KAOS_UNCONFINED_NONCOHERENT} : 0u) |
		       ((s.flags & kStreamOwnMmu) != 0 ? uint32_t{KAOS_UNCONFINED_OWN_MMU} : 0u);
	}
	// What a dead stream had on loan is the ledger's. What its lease depends on is read in the same
	// step, so a supply bound later is one that this death did not have.
	static void quarantine(StreamSlot& s, uint64_t pages)
	{
		LeaseSlot& l = lease_at(s.link);
		hwlife::QRecord r{};
		r.device_id = s.device_id;
		r.lease_koid = koid_of(l.header);
		r.domain_koid = owner_koid(l.header);
		r.table = s.table;
		r.pages = pages;
		const GraphGuard g;
		for (uint32_t i = 0; i < hwlife::kLeaseSupplies; i++) {
			r.supply_koid[i] = l.supply_koid[i];
		}
		(void)Quarantine::keep_locked(Graph<W>::ledger(), r); // no record left: lost for good
		if (s.direct_slot < kDirectMax) {
			Graph<W>::state.direct[s.direct_slot] = 0;
		}
	}

	// ---- Severing ----------------------------------------------------------------------------

	struct Cleared {
		bool now = false, console = false;
		bool leaves = false; // its parent first
		typename Wait::Watchers to;
	};
	// Under the lease's lock.
	static void clear_if_over(LeaseSlot& l, Cleared& c)
	{
		if (state(l) == LeaseState::Severing &&
		    (kFlaws.clear_early ? l.derived_head == 0 : l.derived == 0) &&
		    (l.children == 0 || kFlaws.parent_first)) {
			if (l.parent == 0) {
				clear(l, c);
			} else if (l.leaves == LeaseLeaves::No) {
				l.leaves = LeaseLeaves::Now;
				c.leaves = true;
			}
		}
	}
	static void clear(LeaseSlot& l, Cleared& c)
	{
		c.now = true;
		c.console = (l.flags & kLeaseConsole) != 0;
		Wait::watchers(l.header, kLease, c.to);
		set_state(l, LeaseState::Clear);
	}
	// A child gives back what it covered before it says that it is Clear, so whoever hears that can
	// have it again. Its slot is there until it Has left.
	static void announce(LeaseSlot& l, Cleared& c)
	{
		if (c.leaves) {
			// The parent may die of this, but it waits for its children.
			k().release_ref(lease_slot(l.parent).header, l.parent_gen);
			leave(l);
			const Guard g(&l.header.lock, obj::kRankObject);
			clear(l, c);
			l.leaves = LeaseLeaves::Has;
		}
		if (c.console) {
			P::console_resume();
		}
		if (c.now) {
			Wait::post(c.to, KAOS_WS_CLEAR);
			Work::changed();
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
			if (why != kLeaseForced) { // §4.8: its holder says that its devices are quiet
				for (Idx i = l.streams; i != 0; i = stream_at(i).next_stream) {
					Quarantine::ended(stream_at(i).decide);
				}
			}
			if (l.children != 0 && !kFlaws.parent_first) {
				Work::push(l.header); // from here on there will be no more of them
				return;
			}
		}
		sever_step(l);
		Cleared c; // if there was nothing: else its last teardown does it
		{
			const Guard g(&l.header.lock, obj::kRankObject);
			clear_if_over(l, c);
		}
		announce(l, c);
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
				if (state(l) != LeaseState::Severing || l.derived_head == 0 ||
				    (l.children != 0 && !kFlaws.parent_first)) {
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
		return l.derived == 0 && l.children == 0 && l.bindings == 0 &&
		       (l.parent == 0 || l.leaves == LeaseLeaves::Has);
	}
	// Destroyed with things still derived from it, it waits for their ends.
	static bool lease_ends(obj::ObjectHeader& o)
	{
		if (lease_of(o).bindings != 0 && state(lease_of(o)) == LeaseState::Clear) {
			Supply<P, S>::lease_gone(o);
		}
		if (!lease_quiet(o) || !Work::idle(o)) {
			return false;
		}
		Wait::source_ends(o);
		return true;
	}
};

} // namespace kaos::core::hw

#include "supply.hpp" // IWYU pragma: keep
