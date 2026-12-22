// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One domain with one thread whose steps a test writes, calling the kernel by its real dispatch.
#pragma once

#include "host_kernel.hpp"

#include <memory>

namespace kaos::hosttest {

using core::object::DomainSlot;
using core::sched::ThreadSlot;
using crucible::Frame;
using host::LambdaThread;
using host::MachineBuilder;
using host::user_call;
using host::UserStep;
using obj::Status;
using Threads = HostKernel::Threads;
using Sched = HostKernel::Sched;

constexpr uint64_t kData = 0x40000, kReadOnly = 0x50000, kUnmapped = 0x60000;
constexpr uint64_t kMain = 0x10000, kExits = 0x11000;
constexpr uint64_t kArgs = kData, kConfig = kData + 0x100, kOut = kData + 0x200;

struct Rig {
	HostKernel k;
	host::HostMachine& m;
	obj::CapTable root{};
	uint64_t domain_h = 0, context_h = 0, thread_h = 0;
	DomainSlot* d = nullptr;
	std::byte* data = nullptr;
	uint64_t self = 0, me = 0, ctx = 0; // in the domain's table
	bool over = false;

	explicit Rig(host::HostMachine& machine, uint32_t authorities = KAOS_AUTH_LOG)
	    : k(machine, 1), m(machine)
	{
		m.on_core(0, [&] {
			(void)obj::table_init<HostKernel::World>(root);
			(void)Threads::domain_create(0, authorities, KAOS_RIGHTS_COMMON, root, k.koids[0],
			                             domain_h);
			d = &core::object::domain_of(*named(domain_h));
			data = m.phys(k.map_page(*d, kData, sv::ProtR | sv::ProtW) << 12, 4096);
			(void)k.map_page(*d, kReadOnly, sv::ProtR);
		});
		k.use_scheduler();
		k.on_call = [](uint32_t c, ThreadSlot& t, Frame& f) {
			HostKernel::Calls::dispatch(c, t, f);
		};
	}
	obj::ObjectHeader* named(uint64_t h)
	{
		obj::Kernel<HostKernel::World, core::object::Kinds<HostKernel::World>>::Pinned p;
		return k.kernel.lookup(root, h, 0, 0, p) == Status::ok ? p.obj : nullptr;
	}
	template <class T> T& at(uint64_t va) { return *reinterpret_cast<T*>(data + (va - kData)); }

	kaos_thread_args& args()
	{
		auto& a = at<kaos_thread_args>(kArgs) = {};
		a.sched = ctx;
		a.pc = kExits;
		return a;
	}
	// Runs `next` as the domain's thread until it says it is done (exit_test), then ends it.
	void run(std::function<UserStep(const Frame&)> next)
	{
		m.script_for_entry(kMain, std::make_unique<LambdaThread>(std::move(next)));
		m.on_core(0, [&] {
			kaos_sched_config c{};
			c.kind = KAOS_SCHED_FIXED;
			c.priority = 100;
			(void)Sched::context_create(c, false, 0, KAOS_RIGHTS_COMMON | KAOS_RIGHT_BIND, root,
			                            k.koids[0], context_h);
			(void)Threads::thread_create(*d, core::sched::context_of(*named(context_h)),
			                             {.pc = kMain}, KAOS_RIGHTS_COMMON, root, k.koids[0],
			                             thread_h);
			give(*named(domain_h), KAOS_RIGHTS_COMMON, self);
			give(*named(thread_h), KAOS_RIGHTS_COMMON, me);
			give(*named(context_h), KAOS_RIGHTS_COMMON | KAOS_RIGHT_BIND, ctx);
			(void)Sched::start(core::sched::thread_of(*named(thread_h)));
			Sched::schedule(0);
		});
		(void)m.run_until([&] { return over; }, 10'000'000);
	}
	void give(obj::ObjectHeader& o, uint32_t rights, uint64_t& h)
	{
		(void)k.kernel.install(d->table, o, obj::generation(o.state), rights, true, h);
	}
	// What domain_kill and the reap will do (M11.death): its threads end, its handles close. True:
	// every slot and frame is back.
	bool all_back()
	{
		while (d->threads != 0) {
			const uint32_t left = d->live_threads;
			m.on_core(0, [&] {
				Sched::kill(Threads::thread_at(d->threads), 0);
				if (k.current[0] == nullptr) {
					Sched::schedule(0);
				}
			});
			(void)m.run_until([&] { return d->live_threads != left; }, 1000);
			if (d->live_threads == left) {
				return false;
			}
		}
		m.on_core(0, [&] {
			using W = HostKernel::World;
			while (!HostKernel::Vm::teardown_step(*d)) { // they may hold the domain's own objects
			}
			const uint32_t end = d->table.leaves * obj::kLeafSlots;
			for (uint32_t at = 0; at < end; at++) {
				const uint64_t w0 = obj::detail::slot_ptr<W>(d->table, at)->w0;
				if (obj::w0_state(w0) == obj::SlotState::live) {
					(void)k.kernel.cap_close(d->table, obj::make_handle(obj::w0_gen(w0), at),
					                         false);
				}
			}
			for (const uint64_t h : {thread_h, context_h, domain_h}) {
				(void)k.kernel.cap_close(root, h, false);
			}
			k.reclaim_all();
			obj::table_release<W>(root);
		});
		return k.slots_out(obj::Kind::thread) == 0 && k.slots_out(obj::Kind::sched_context) == 0 &&
		       k.slots_out(obj::Kind::domain) == 0 && k.slots_out(obj::Kind::memory) == 0 &&
		       k.slots_out(obj::Kind::lease) == 0 && k.slots_out(obj::Kind::window) == 0 &&
		       k.slots_out(obj::Kind::line) == 0 && k.frames_out == k.frames_at_start;
	}
};

inline UserStep leave()
{
	return user_call(KAOS_SYS_THREAD_EXIT, 0);
}

} // namespace kaos::hosttest
