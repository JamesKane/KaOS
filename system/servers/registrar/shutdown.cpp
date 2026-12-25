// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "shutdown.hpp"

#include "requests.hpp"

#include <AppDefs.h>
#include <OS.h>
#include <kaos/abi/ipc.h>
#include <kaos/crash.h>
#include <kaos/service/service.hpp>

namespace kaos::registrar {

namespace {
constexpr bigtime_t kQuitTime = 10'000'000, kLook = 10'000;
constexpr int32 kPriority = 10;
constexpr uint64_t kKilled = KAOS_EXIT_SIGNALED + 9;
} // namespace

void Shutdown::run()
{
	start_thread(work, reinterpret_cast<uint64_t>(this), kPriority, "shutdown");
}

void Shutdown::serve(std::unique_ptr<BMessage> request, const Asking& who)
{
	Job job{.request = std::move(request), .who = who};
	status_t status = B_OK;
	if (job.request->what != kShutDown) {
		// The alert is the dialog service's, for the app_server: there is neither yet.
		status = who.grants.has(policy::Grant::SystemWindows) ? B_NOT_SUPPORTED : B_NOT_ALLOWED;
	} else if (!who.grants.trusted() && !who.grants.has(policy::Grant::SystemPower)) {
		status = B_NOT_ALLOWED; // a service has no say in it either
	} else if (__atomic_exchange_n(&under_way_, 1, __ATOMIC_ACQ_REL) != 0) {
		status = B_BUSY;
	}
	if (status != B_OK) {
		BMessage reply(B_REPLY);
		job.reply(reply, status);
		return;
	}
	jobs_.put(std::move(job));
}

void Shutdown::work(uint64_t shutdown)
{
	Shutdown& s = *reinterpret_cast<Shutdown*>(shutdown);
	for (;;) {
		const Job job = s.jobs_.take();
		// Nobody can be asked whether they are sure: whoever sent it is a tool of the user's.
		std::vector<uint64> asked;
		for (;;) {
			uint64 id = 0;
			{
				const Hold hold(s.s_.lock);
				id = s.s_.roster.next_to_quit(asked, job.who.team);
			}
			if (id == 0) {
				break;
			}
			asked.push_back(id);
			s.end(id);
		}
		// `init` ends the registrar first, so the answer goes before.
		BMessage reply(B_REPLY);
		job.reply(reply, B_OK);
		if (const status_t r = s.off(job.request->GetBool("reboot", false)); r != B_OK) {
			log("init does not end the system: " + std::to_string(r));
			__atomic_store_n(&s.under_way_, 0, __ATOMIC_RELEASE);
		}
	}
}

bool Shutdown::gone(uint64 id)
{
	const Hold hold(s_.lock);
	const Entry* const e = s_.roster.by_id(id);
	return e == nullptr || !e->alive();
}

void Shutdown::end(uint64 id)
{
	BMessenger to;
	std::string name;
	kaos_koid_t team = 0;
	{
		const Hold hold(s_.lock);
		const Entry* const e = s_.roster.by_id(id);
		if (e == nullptr) {
			return;
		}
		to = e->messenger;
		team = e->team;
		name = e->signature;
	}
	[[maybe_unused]] const bigtime_t until = system_time() + kQuitTime;
	BMessage quit(B_QUIT_REQUESTED), reply;
	(void)quit.AddBool("_shutdown_", true);
	const status_t sent = to.SendMessage(&quit, &reply, kQuitTime, kQuitTime);
	const bool refused = sent == B_OK && !reply.GetBool("result", true);
#ifndef KAOS_REGISTRAR_FLAW_NO_WAIT
	while (!refused && !gone(id) && system_time() < until) {
		(void)snooze(kLook);
	}
#endif
	if (gone(id)) {
		return;
	}
	// The question "Kill or cancel?" needs the dialog service. Without it nothing holds the end up.
	log(name + (refused ? " does not want to end" : " does not end") + ", and is killed");
	bool killed = false;
	{
		const Hold hold(s_.lock);
		const auto t = s_.teams.find(team);
		killed = t != s_.teams.end() && t->second.domain != 0 &&
		         kcall(KAOS_SYS_DOMAIN_KILL, t->second.domain, kKilled).status == KAOS_OK;
	}
	// A spawned one has no Domain here: it ends when `init` ends what is left.
	const bigtime_t dead = system_time() + kQuitTime;
	while (killed && !gone(id) && system_time() < dead) {
		(void)snooze(kLook);
	}
}

status_t Shutdown::off(bool reboot)
{
	const Caller c = me();
	c.words[0] = reboot ? KAOS_INIT_REBOOT : KAOS_INIT_POWER_OFF;
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
	                                         KAOS_INIT_SHUTDOWN, kaos_meta(1, 0), 0, 0);
	return r.status == KAOS_OK && r.r1 == KAOS_INIT_DONE ? B_OK : B_ERROR;
}

} // namespace kaos::registrar
