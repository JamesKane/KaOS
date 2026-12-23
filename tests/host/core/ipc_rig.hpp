// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Threads in domains of their own, whose calls a test gives one at a time and whose answers it
// reads (ipc_test, paging_test).
#pragma once

#include "host_kernel.hpp"

#include <array>
#include <deque>
#include <memory>

using namespace kaos;
using namespace kaos::hosttest;
using core::object::DomainSlot;
using core::sched::SchedContextSlot;
using core::sched::State;
using core::sched::ThreadSlot;
using crucible::Frame;
using host::LambdaThread;
using host::MachineBuilder;
using host::user_call;
using host::UserStep;
using obj::Status;
using Threads = HostKernel::Threads;
using Sched = HostKernel::Sched;
using World = HostKernel::World;

namespace {

constexpr uint32_t kAll = KAOS_RIGHTS_COMMON;
constexpr uint32_t kBoth = kAll | KAOS_RIGHT_CALL | KAOS_RIGHT_REPLY;

struct Answer {
	uint64_t status = ~0ull, r1 = 0, r2 = 0, r3 = 0, r4 = 0;
};

struct Party {
	DomainSlot* d = nullptr;
	ThreadSlot* t = nullptr;
	uint64_t koid = 0;
	uint64_t* page = nullptr;
	std::deque<UserStep> steps;
	bool busy = false;
	Answer last;
};

struct Rig {
	HostKernel k;
	host::HostMachine& m;
	obj::CapTable root{};
	std::vector<uint64_t> handles;
	std::deque<Party> parties;
	SchedContextSlot* x = nullptr;
	uint64_t next_pc = 0x10000;

	explicit Rig(host::HostMachine& machine, uint32_t cores = 1, uint32_t slots = 512)
	    : k(machine, cores, slots), m(machine)
	{
		m.on_core(0, [&] {
			(void)obj::table_init<World>(root);
			kaos_sched_config c{};
			c.kind = KAOS_SCHED_FIXED;
			c.priority = 100;
			(void)Sched::context_create(c, false, 0, kAll, root, k.koids[0], keep());
			x = &core::sched::context_of(*named(handles.back()));
		});
		k.use_scheduler();
		k.on_call = [](uint32_t c, ThreadSlot& t, Frame& f) {
			HostKernel::Calls::dispatch(c, t, f);
		};
	}
	uint64_t& keep() { return handles.emplace_back(0); }
	obj::ObjectHeader* named(uint64_t h, obj::CapTable* in = nullptr)
	{
		obj::Kernel<World, core::object::Kinds<World>>::Pinned p;
		return k.kernel.lookup(in != nullptr ? *in : root, h, 0, 0, p) == Status::ok ? p.obj
		                                                                             : nullptr;
	}
	DomainSlot& domain()
	{
		(void)Threads::domain_create(0, KAOS_AUTH_LOG, kAll, root, k.koids[0], keep());
		return core::object::domain_of(*named(handles.back()));
	}
	// A thread that waits for steps, in `in` or a domain of its own.
	Party& party(DomainSlot* in = nullptr, bool page = true,
	             std::function<UserStep(const Frame&)> script = {})
	{
		Party& p = parties.emplace_back();
		const uint64_t pc = next_pc += 0x1000;
		if (!script) {
			script = [&p](const Frame& f) {
				if (p.busy) {
					const uint64_t* a = &f.x[crucible::rv64::reg(10)];
					p.last = {a[0], a[1], a[2], a[3], a[4]};
					p.busy = false;
				}
				if (p.steps.empty()) {
					return user_call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
				}
				p.busy = true;
				const UserStep s = p.steps.front();
				p.steps.pop_front();
				return s;
			};
		}
		m.script_for_entry(pc, std::make_unique<LambdaThread>(std::move(script)));
		m.on_core(0, [&] {
			p.d = in != nullptr ? in : &domain();
			const uint32_t pfn = page ? HostKernel::FrameWorld::alloc(true) : 0;
			p.page = page ? HostKernel::P::message_words(pfn) : nullptr;
			(void)Threads::thread_create(*p.d, *x, {.pc = pc, .msg_pfn = pfn}, kAll, root, keep(),
			                             &p.koid);
			p.t = &core::sched::thread_of(*named(handles.back()));
			(void)Sched::start(*p.t);
			if (k.current[0] == nullptr) {
				Sched::schedule(0);
			}
		});
		return p;
	}
	uint64_t give(Party& p, obj::ObjectHeader& o, uint32_t rights)
	{
		uint64_t h = 0;
		m.on_core(0, [&] {
			(void)k.kernel.install(p.d->table, o, obj::generation(o.state), rights, true, h);
		});
		return h;
	}
	// An endpoint whose only handle is `p`'s.
	uint64_t endpoint(Party& p, uint32_t limit = 0)
	{
		uint64_t h = 0;
		m.on_core(
		    0, [&] { (void)HostKernel::Ipc::endpoint_create(0, 0, limit, kBoth, p.d->table, h); });
		return h;
	}
	// Something to send: a Memory with one handle in `p`.
	uint64_t memory(Party& p)
	{
		uint64_t h = 0;
		m.on_core(0, [&] {
			core::vm::ObjRef r{};
			(void)HostKernel::Vm::create(0, 1, 0, 1, k.koids[0], r);
			(void)k.kernel.install(p.d->table, HostKernel::Vm::at(r).header, r.gen,
			                       kAll | KAOS_RIGHT_MAP_READ, false, h);
		});
		return h;
	}
	core::ipc::EndpointSlot& slot(Party& p, uint64_t h)
	{
		return core::ipc::endpoint_of(*named(h, &p.d->table));
	}
	static bool blocked(const Party& p)
	{
		const State s = Threads::state(*p.t);
		return s == State::Parked || (p.busy && s == State::Blocked);
	}
	// Until every thread waits, for a step or in a call, or has ended.
	void settle()
	{
		(void)m.run_until(
		    [&] {
			    return std::ranges::all_of(parties, [](const Party& p) {
				    return Threads::state(*p.t) == State::Exited || blocked(p) ||
					       (!p.busy && p.steps.empty());
			    });
		    },
		    100'000);
	}
	Answer run(Party& p, UserStep s)
	{
		p.steps.push_back(s);
		settle();
		return p.busy ? Answer{.status = 999} : p.last; // 999: it waits
	}
	void kill(Party& p)
	{
		m.on_core(0, [&] {
			Sched::kill(*p.t, 0);
			if (k.current[0] == nullptr) {
				Sched::schedule(0);
			}
		});
		(void)m.run_until([&] { return Threads::state(*p.t) == State::Exited; }, 100'000);
	}
	void close_all(DomainSlot& d)
	{
		const uint32_t end = d.table.leaves * obj::kLeafSlots;
		for (uint32_t at = 0; at < end; at++) {
			const uint64_t w0 = obj::detail::slot_ptr<World>(d.table, at)->w0;
			if (obj::w0_state(w0) == obj::SlotState::live) {
				(void)k.kernel.cap_close(d.table, obj::make_handle(obj::w0_gen(w0), at), false);
			}
		}
	}
	uint32_t held(const Party& p) const
	{
		uint32_t n = 0;
		for (uint32_t at = 0; at < p.d->table.leaves * obj::kLeafSlots; at++) {
			n += obj::w0_state(obj::detail::slot_ptr<World>(p.d->table, at)->w0) ==
			     obj::SlotState::live;
		}
		return n;
	}
	bool all_back()
	{
		m.on_core(0, [&] {
			for (Party& p : parties) {
				(void)Sched::Reap::kill(*p.d, 0);
			}
			k.reclaim_all(); // the kills
			if (k.current[0] == nullptr) {
				Sched::schedule(0);
			}
		});
		(void)m.run_until(
		    [&] {
			    return std::ranges::all_of(
			        parties, [](const Party& p) { return Threads::state(*p.t) == State::Exited; });
		    },
		    100'000);
		m.on_core(0, [&] {
			for (const uint64_t h : handles) {
				(void)k.kernel.cap_close(root, h, false);
			}
			k.reclaim_all();
			k.stop_devices();
			obj::table_release<World>(root);
		});
		bool ok = k.frames_out == k.frames_at_start && HostKernel::Hw::lost_pages() == 0;
		for (const obj::Kind kind :
		     {obj::Kind::thread, obj::Kind::sched_context, obj::Kind::domain, obj::Kind::memory,
		      obj::Kind::endpoint, obj::Kind::badge, obj::Kind::signal, obj::Kind::wait_set,
		      obj::Kind::registration, obj::Kind::doorbell, obj::Kind::lease, obj::Kind::window,
		      obj::Kind::line, obj::Kind::stream, obj::Kind::trap, obj::Kind::part,
		      obj::Kind::supply, obj::Kind::supply_link}) {
			if (k.slots_out(kind) != 0) {
				std::fprintf(stderr, "kind %u: %u slots out\n", uint32_t(kind), k.slots_out(kind));
				ok = false;
			}
		}
		return ok;
	}
};

[[maybe_unused]] UserStep call(uint64_t h, uint64_t tag, uint64_t meta = 0, uint64_t deadline = 0)
{
	return user_call(KAOS_SYS_IPC_CALL, h, tag, meta, deadline);
}
[[maybe_unused]] UserStep recv(uint64_t h, uint64_t deadline = 0)
{
	return user_call(KAOS_SYS_IPC_RECV, h, deadline);
}
[[maybe_unused]] UserStep reply(uint64_t token, uint64_t tag, uint64_t meta = 0)
{
	return user_call(KAOS_SYS_IPC_REPLY, token, tag, meta);
}
[[maybe_unused]] UserStep reply_recv(uint64_t token, uint64_t tag, uint64_t meta, uint64_t h,
                                     uint64_t deadline = 0)
{
	return user_call(KAOS_SYS_IPC_REPLY_RECV, token, tag, meta, h, deadline);
}
[[maybe_unused]] UserStep close(uint64_t h)
{
	return user_call(KAOS_SYS_CAP_CLOSE, h);
}

} // namespace
