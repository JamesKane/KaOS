// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A service as a test's table wants it (LLD-03.2 §8): its arguments say what it does, in their
// order. `run=<scenario>` is a client's part, and says in the kernel's log how it went.
//
//   serve       answers at its endpoint, with a thread of its own
//   ready       tells `init`
//   wait        until STOP, then goes on
//   deaf        for ever, whatever `init` says
//   nap=<ms>    sleeps
//   crash       writes its startup block, which is read only
//   exit=<n>    ends
#include "service.hpp"

#include <initializer_list>
#include <kaos/abi/structs.h>

namespace scenario {

namespace {

void receive(uint64_t /*argument*/)
{
	const kaos::Caller me = kaos::service::me();
	for (;;) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, self().endpoint, 0, 0, 0, 0);
		if (r.status != KAOS_OK || r.r1 == kEnd) {
			(void)kcall(KAOS_SYS_DOMAIN_KILL, self().startup.slot(KAOS_SLOT_DOMAIN), 9);
			return;
		}
		if (kaos_meta_from_kernel(r.r2) != 0 || r.r1 == kHang) {
			continue;
		}
		me.words[0] = koid_of(self().startup.slot(KAOS_SLOT_DOMAIN));
		(void)kcall(KAOS_SYS_IPC_REPLY, r.r4, 0, kaos_meta(1, 0));
	}
}

bool run(kstd::StrView name)
{
	for (const Scenario* list :
	     {kInitScenarios, kLaunchScenarios, kServerScenarios, kDeviceScenarios, kVirtioScenarios,
	      kGenericScenarios, kBlockScenarios, kNetScenarios, kFileScenarios}) {
		for (; list->name != nullptr; list++) {
			if (name == list->name) {
				list->run();
				Line() << "scenario " << name << ": ok";
				return true;
			}
		}
	}
	return false;
}

[[gnu::noinline]] void crash(volatile uint64_t* at)
{
	*at = 1;
}

} // namespace

Line::Line()
{
	*this << self().startup.string(self().startup.header().signature) << ": ";
}
Line::~Line()
{
	cut(399);
	put('\n');
	(void)kcall(KAOS_SYS_LOG_WRITE, reinterpret_cast<uint64_t>(data()), size());
}

void wrong(const char* what, uint32_t line, uint64_t value)
{
	Line() << "FAIL line " << line << ": " << what << ", " << value;
	__builtin_trap(); // the test need not wait for its time to be over
}
void pause_ms(uint64_t ms)
{
	kaos::service::sleep_until(now() + ms * 1'000'000);
}
uint64_t* words()
{
	return kaos::service::me().words;
}
kaos_koid_t koid_of(kaos_handle_t h)
{
	kaos_cap_info i{};
	(void)kcall(KAOS_SYS_CAP_INFO, h, reinterpret_cast<uint64_t>(&i));
	return i.koid;
}
uint64_t lookup(kstd::StrView signature, kaos_handle_t& badge, uint64_t& generation)
{
	uint64_t* const w = words();
	w[0] = signature.size();
	__builtin_memcpy(&w[1], signature.data(), signature.size());
	const kaos_sysret r =
	    call(self().init, KAOS_INIT_LOOKUP, 1 + static_cast<uint32_t>(signature.size() + 7) / 8);
	NEED(r.status == KAOS_OK, r.status);
	if (r.r1 == KAOS_INIT_DONE) {
		generation = w[0];
		badge = w[1];
	}
	return r.r1;
}

} // namespace scenario

int kaos::service::service_main()
{
	using namespace scenario;
	for (uint32_t i = 1; i < self().startup.header().argc; i++) {
		const kstd::StrView a{self().startup.argument(i)};
		const auto number = [&](size_t from) {
			uint64_t v = 0;
			for (; from < a.size() && a[from] >= '0' && a[from] <= '9'; from++) {
				v = v * 10 + static_cast<uint64_t>(a[from] - '0');
			}
			return v;
		};
		if (a == "serve") {
			NEED(spawn(receive, 0, 90, "service.receiver"), 0);
		} else if (a == "ready") {
			ready();
		} else if (a == "wait") {
			wait_for_stop();
		} else if (a == "deaf") {
			for (;;) {
				pause_ms(100'000);
			}
		} else if (a.substr(0, 4) == "nap=") {
			pause_ms(number(4));
		} else if (a == "crash") {
			crash(reinterpret_cast<volatile uint64_t*>(
			    const_cast<kaos_startup_header*>(&self().startup.header())));
		} else if (a.substr(0, 5) == "exit=") {
			return static_cast<int>(number(5));
		} else {
			NEED(a.substr(0, 4) == "run=" && run(a.substr(4)), i);
		}
	}
	return 0;
}
