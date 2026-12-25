// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The lookup endpoint (LLD-03.4 §3.1, §4.6): words, for runtime_loader and libroot. One thread
// answers from tables. A session with a service is made by a worker of that service's own, so one
// that hangs holds up nobody who wants another.
#include "server.hpp"

#include <cstring>
#include <kaos/abi/ipc.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/debugclient/debugclient.hpp>
#include <kaos/fs/protocol.h>
#include <kaos/loader/client.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/lookup/protocol.h>
#include <kaos/messenger.h>
#include <kaos/service/service.hpp>

namespace kaos::registrar {

namespace {

constexpr uint64_t kSecond = 1'000'000'000, kMs = 1'000'000;
constexpr uint64_t kSessionWait = 5 * kSecond; // for one call; the worker then tries another team
constexpr const char* kLoader = "application/x-vnd.kaos-loader";
constexpr int32 kLookupPriority = 24, kWorkerPriority = 20;

kstd::StrView view(const std::string& s)
{
	return {s.data(), s.size()};
}

// §4.4 of LLD-03.6: what a context takes of a core, in parts per million; 0: it is none.
int64_t share_of(uint64_t priority, uint64_t& budget_us, uint64_t& period_us)
{
	if (budget_us == 0) {
		budget_us = 800;
		period_us = 10'000;
	}
	if (priority < 192 || priority > 252 || (priority - 192) % 3 != 0 || period_us < 1000 ||
	    period_us > 100'000 || budget_us > 2000 || budget_us > period_us) {
		return 0;
	}
	return int64_t(budget_us * 1'000'000 / period_us);
}

} // namespace

void Server::receive(uint64_t /*argument*/)
{
	Server& s = *g_server;
	const Caller c = me();
	const kaos_handle_t endpoint = service::self().endpoint;
	for (;;) {
		uint64_t until = 0;
		std::vector<uint64_t> late;
		{
			const Hold hold(s.lock);
			late = s.lookups.expire(service::now(*c.support));
			until = s.lookups.first_end();
		}
		s.answer(c, late, KAOS_LOOKUP_TIMED_OUT);
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, endpoint, until, 0, 0, 0);
		if (r.status == KAOS_TIMED_OUT) {
			continue;
		}
		if (r.status != KAOS_OK) {
			return; // the endpoint is gone, and `init` with it
		}
		Ask ask(c.words, r, KAOS_LOOKUP_BAD_REQUEST);
		s.take(ask);
	}
}

void Server::take(Ask& ask)
{
	// A service's badge is `init`'s: its value stands for the team, and is no koid.
	const kaos_koid_t team = ask.badge;
	if (ask.kernel) {
		(void)ask.take_token();
		if (ask.tag == KAOS_KMSG_BADGE_GONE) {
			gone(team);
		}
		return;
	}
	{
		const Hold hold(lock);
		if ((ask.badge & KAOS_BADGE_INIT) != 0) {
			teams[team].service = true;
		}
		roster.used(team, system_time());
	}
	switch (ask.tag) {
	case KAOS_LOOKUP_PROBE:
		ask.words[0] = KAOS_LOOKUP_VERSION;
		return ask.answer(KAOS_LOOKUP_DONE, 1);
	case KAOS_LOOKUP_LOOKUP:
		return look_up(ask, team);
	case KAOS_LOOKUP_MESSENGER:
		return give_door(ask, team);
	case KAOS_LOOKUP_RT_CONTEXT:
		return give_context(ask, team);
	case KAOS_LOOKUP_CRASHED:
		return crashed(ask);
#ifdef KAOS_REGISTRAR_TEST_ORDERS
	case 0x600D'B1E5: // a test's: it ends here and now
		(void)kcall(KAOS_SYS_DOMAIN_KILL, service::self().startup.slot(KAOS_SLOT_DOMAIN), 9);
		return;
#endif
	default:
		return;
	}
}

void Server::look_up(Ask& ask, kaos_koid_t team)
{
	const uint64_t length = ask.count >= 3 ? ask.words[1] : 0;
	if (length == 0 || length > KAOS_LOOKUP_NAME_MAX || ask.caps != 0 ||
	    ask.count != 2 + (length + 7) / 8) {
		return;
	}
	const std::string name(reinterpret_cast<const char*>(&ask.words[2]), length);
	const uint64_t wait = std::min(ask.words[0], uint64_t{KAOS_LOOKUP_WAIT_MAX});
	const int number = find_service(name);
	if (number < 0) {
		return ask.answer(KAOS_LOOKUP_NOT_FOUND);
	}
	Lookups::Kept kept;
	Lookups::Asked asked = Lookups::Asked::TooMany;
	const uint64_t now = service::now(*me().support);
	{
		const Hold hold(lock);
		const auto known = teams.find(team);
		Asker asker;
		if (known != teams.end()) {
			asker = {.grants = &known->second.grants, .service = known->second.service};
		}
		uint32_t flags = 0;
		if (!services()[size_t(number)].allows(asker, flags)) {
			return ask.answer(KAOS_LOOKUP_NOT_ALLOWED);
		}
		// Its token is in the table before the worker can look: the lock is still held.
		const uint64_t token = ask.take_token();
		asked = lookups.ask(
		    number, {.token = token, .team = team, .flags = flags, .until = now + wait * kMs},
		    kept);
		if (asked == Lookups::Asked::Kept) {
			// A copy, made under the lock: a service that starts again closes the badge.
			kept.badge =
			    kcall(KAOS_SYS_CAP_COPY, kept.badge, uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT)
			        .r1;
		}
		if (asked != Lookups::Asked::Waits) {
			Ask again(ask.words, token, ask.tag, ask.badge, KAOS_LOOKUP_LIMIT);
			if (asked == Lookups::Asked::Kept && kept.badge != 0) {
				again.words[0] = services()[size_t(number)].kind;
				again.words[1] = kept.generation;
				again.give(KAOS_LOOKUP_DONE, kept.badge, 2);
			} else if (asked == Lookups::Asked::Kept) {
				again.answer(KAOS_LOOKUP_NO_MEMORY);
			}
			return;
		}
	}
	wake(number);
}

void Server::give_door(Ask& ask, kaos_koid_t team)
{
	uint64_t cookie = 0;
	{
		const Hold hold(lock);
		Team& t = teams[team];
		if (t.doors >= KAOS_LOOKUP_WAITING_MAX) {
			return ask.answer(KAOS_LOOKUP_LIMIT);
		}
		t.doors++;
		cookie = next_door++;
		doors[cookie] = {.badge = team, .team = team};
	}
	kaos_handle_t badge = 0;
	const status_t s = BPrivate::mint(BPrivate::messenger_for(desk, cookie, true), &badge);
	if (s != B_OK || badge == 0) {
		const Hold hold(lock);
		doors.erase(cookie);
		teams[team].doors--;
		return ask.answer(KAOS_LOOKUP_NO_MEMORY);
	}
	ask.give(KAOS_LOOKUP_DONE, badge, 0); // if it does not arrive, the desk hears that it is gone
}

void Server::give_context(Ask& ask, kaos_koid_t team)
{
	if (ask.count != 4 || ask.caps != 1) {
		return;
	}
	const uint64_t priority = ask.words[0];
	uint64_t budget = ask.words[1], period = ask.words[2];
	kaos_thread_info info{};
	if (kcall(KAOS_SYS_THREAD_INFO, ask.got[0], reinterpret_cast<uint64_t>(&info)).status !=
	    KAOS_OK) {
		return;
	}
	if (info.domain_koid != team) { // a child has its parent's badge too
		return ask.answer(KAOS_LOOKUP_NOT_ALLOWED);
	}
	const Hold hold(lock);
	const auto known = teams.find(team);
	if (known == teams.end() || known->second.domain == 0 ||
	    !known->second.grants.has(policy::Grant::Realtime)) {
		return ask.answer(KAOS_LOOKUP_NOT_ALLOWED);
	}
	const int64_t share = share_of(priority, budget, period);
	if (share == 0) {
		return;
	}
	Team& t = known->second;
	if (t.rt_given + share > t.grants.rt_share) {
		return ask.answer(KAOS_LOOKUP_LIMIT);
	}
	kaos_handle_t context =
	    kcall(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_FIXED, priority, kMs, budget * 1000, period * 1000)
	        .r1;
	// Straight into its table: a reply only carries what can be passed on.
	const kaos_sysret r =
	    kcall(KAOS_SYS_CAP_COPY, context, uint32_t{KAOS_RIGHT_BIND} | KAOS_RIGHT_INSPECT, t.domain);
	close(context);
	if (r.status != KAOS_OK || r.r1 == 0) {
		return ask.answer(KAOS_LOOKUP_NO_MEMORY);
	}
	t.rt_given += share; // it never falls: a context that is given back cannot be seen
	ask.words[0] = r.r1;
	ask.answer(KAOS_LOOKUP_DONE, 1);
}

// The dialog about it comes with the app_server; the report is written already (LLD-03.7 §4.6).
void Server::crashed(Ask& ask)
{
	if ((ask.badge & KAOS_BADGE_INIT) == 0 || ask.count < 4 ||
	    ask.words[3] > KAOS_LOOKUP_NAME_MAX || ask.count != 4 + (ask.words[3] + 7) / 8) {
		return ask.answer((ask.badge & KAOS_BADGE_INIT) == 0 ? KAOS_LOOKUP_NOT_ALLOWED
		                                                     : KAOS_LOOKUP_BAD_REQUEST);
	}
	const std::string report(reinterpret_cast<const char*>(&ask.words[4]), ask.words[3]);
	const kaos_koid_t team = ask.words[0];
	std::string name;
	{
		const Hold hold(lock);
		const auto known = teams.find(team);
		name = known != teams.end() ? known->second.name : "a program";
	}
	log(name + " (team " + std::to_string(team) + ") crashed: " + report);
	ask.answer(KAOS_LOOKUP_DONE);
}

// Nobody has the team's lookup badge any more, its children neither.
void Server::gone(kaos_koid_t team)
{
	std::vector<uint64_t> tokens; // their callers are gone too
	std::vector<kaos_handle_t> badges;
	kaos_handle_t domain = 0;
	{
		const Hold hold(lock);
		badges = lookups.forget(team, tokens);
		if (const auto known = teams.find(team);
		    known != teams.end() && known->second.domain != 0) {
			known->second.badge_gone = true; // it is the last of it that is seen, but for its end
		} else if (roster.forget(team); known != teams.end()) {
			domain = known->second.domain;
			teams.erase(known);
		}
	}
	for (kaos_handle_t& b : badges) {
		close(b);
	}
	close(domain);
	answer(me(), tokens, KAOS_LOOKUP_NOT_ALLOWED);
}

void Server::answer(const Caller& c, const std::vector<uint64_t>& tokens, uint32_t tag, int number,
                    const Lookups::Kept& kept)
{
	for (const uint64_t token : tokens) {
		Ask a(c.words, token, KAOS_LOOKUP_LOOKUP, 0, tag);
		if (tag != KAOS_LOOKUP_DONE) {
			continue;
		}
		const kaos_handle_t copy =
		    kcall(KAOS_SYS_CAP_COPY, kept.badge, uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT).r1;
		if (copy == 0) {
			a.answer(KAOS_LOOKUP_NO_MEMORY);
			continue;
		}
		c.words[0] = services()[size_t(number)].kind;
		c.words[1] = kept.generation;
		a.give(KAOS_LOOKUP_DONE, copy, 2);
	}
}

// ---- The workers --------------------------------------------------------------------------------

void Server::wake(int number)
{
	uint32_t& turn = turns_[size_t(number)];
	(void)__atomic_fetch_add(&turn, 1, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&turn), 0);
}
void Server::services_changed()
{
	(void)__atomic_fetch_add(&changes_, 1, __ATOMIC_RELEASE);
	for (size_t i = 0; i < services().size(); i++) {
		wake(int(i));
	}
}

Server::Session Server::session(const Caller& c, int number, kaos_handle_t server,
                                const Lookups::Waiting& who, kaos_handle_t& badge)
{
	const std::string_view signature = services()[size_t(number)].signature;
	const uint64_t until = service::now(*c.support) + kSessionWait;
	std::string name, path;
	kaos_handle_t domain = 0;
	uint64_t exe = 0;
	{
		const Hold hold(lock);
		if (const auto known = teams.find(who.team); known != teams.end()) {
			const Team& t = known->second;
			name = t.name;
			path = t.path;
			exe = t.exe;
			if (t.domain != 0) {
				domain = kcall(KAOS_SYS_CAP_COPY, t.domain,
				               uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_DEBUG |
				                   KAOS_RIGHT_KILL | KAOS_RIGHT_GRANT)
				             .r1;
			}
		}
	}
	uint32_t tag = 0;
	badge = 0;
	const bool with_domain = signature == "application/x-vnd.kaos-syslog_daemon" ||
	                         signature == "application/x-vnd.kaos-debug_server";
	if (with_domain && domain == 0) {
		return Session::Refused; // init's and spawned ones: there is no proof whose it is
	}
	constexpr uint32_t kNotReady = KAOS_REPLY_NOT_READY; // in every protocol
	if (signature == "application/x-vnd.kaos-syslog_daemon") {
		tag = log::open_session(server, c, 0, who.team, view(name), domain, until, badge);
	} else if (signature == "application/x-vnd.kaos-debug_server") {
		tag = debug::open_session(server, c, who.flags, who.team, view(name), view(path), domain,
		                          until, badge);
	} else if (signature == kLoader) {
		tag = loader::open_session(server, c, 0, who.team, exe, badge);
		tag = tag == KAOS_LOADER_IO ? kNotReady : tag;
	} else {
		c.words[0] = who.flags;
		c.words[1] = who.team;
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, server, KAOS_SERVER_SESSION,
		                                         kaos_meta(2, 0), until, 0);
		if (r.status == KAOS_OK && kaos_meta_recv_caps(r.r2) == 1) {
			badge = c.words[kaos_meta_words(r.r2) - 1];
		}
		tag = r.status == KAOS_OK ? uint32_t(r.r1) : kNotReady;
	}
	close(domain);
	if (badge != 0) {
		return Session::Made;
	}
	return tag == kNotReady ? Session::Later : Session::Refused;
}

std::shared_ptr<const Server::Badge> Server::loader(const Caller& c, uint64_t until)
{
	const Hold hold(loader_lock_);
	constexpr std::string_view kName = "loader";
	for (uint64_t i = 0; loader_ != nullptr; i++) {
		c.words[0] = i;
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
		                                         KAOS_INIT_SERVICE, kaos_meta(1, 0), 0, 0);
		if (r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE) {
			break;
		}
		if (c.words[5] == kName.size() &&
		    std::memcmp(&c.words[6], kName.data(), kName.size()) == 0) {
			if (c.words[0] == KAOS_SERVICE_READY && c.words[3] == loader_->generation) {
				return loader_;
			}
			break;
		}
	}
	auto fresh = std::make_shared<Badge>();
	if (service::lookup(c, kLoader, until, fresh->handle) != KAOS_INIT_DONE) {
		return nullptr;
	}
	fresh->generation = c.words[0];
	loader_ = fresh;
	return loader_;
}

// The place of a service that ended is another's: `init` is asked each time, which is one call.
uint32_t Server::find(const Caller& c, int number, kaos_handle_t& server, uint64_t& generation)
{
	kaos_handle_t there = 0;
	uint32_t tag = KAOS_INIT_NOT_READY;
	uint64_t is = 0;
	if (services()[size_t(number)].signature == kLoader) {
		if (const auto l = loader(c, service::now(*c.support) + 1); l != nullptr) {
			there =
			    kcall(KAOS_SYS_CAP_COPY, l->handle, uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT)
			        .r1;
			is = l->generation;
			tag = KAOS_INIT_DONE;
		}
	} else {
		tag = service::lookup(c, services()[size_t(number)].signature, 0, there);
		is = tag == KAOS_INIT_DONE ? c.words[0] : 0;
	}
	close(server);
	server = there;
	if (is != generation) { // 0: it has ended, and what was kept is void already
		generation = is;
		std::vector<kaos_handle_t> old;
		{
			const Hold hold(lock);
			old = lookups.renewed(number, generation);
		}
		for (kaos_handle_t& b : old) {
			close(b);
		}
	}
	return tag;
}

void Server::work(uint64_t service)
{
	Server& s = *g_server;
	const int number = int(service);
	const Caller c = me();
	uint32_t& turn = s.turns_[service];
	kaos_handle_t server = 0;
	uint64_t generation = 0;
	uint32_t changes = 0;
	for (;;) {
		const uint32_t seen = __atomic_load_n(&turn, __ATOMIC_ACQUIRE);
		const uint32_t changed = __atomic_load_n(&s.changes_, __ATOMIC_ACQUIRE);
		Lookups::Waiting who;
		bool wanted = false;
		{
			const Hold hold(s.lock);
			wanted = s.lookups.next(number, who);
		}
		const bool look = changed != changes && generation != 0;
		changes = changed;
		if (!wanted && !look) {
			(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&turn), seen, 0);
			continue;
		}
		const uint32_t tag = s.find(c, number, server, generation);
		if (!wanted) {
			continue;
		}
		const auto pause = [&](uint64_t most) {
			(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&turn), seen,
			            service::now(*c.support) + most);
		};
		if (tag != KAOS_INIT_DONE) {
			// Not ready, or not even in the table yet: one of the volume may still come.
			pause(kSecond);
			continue;
		}
#ifdef KAOS_REGISTRAR_FLAW_ONE_WORKER
		static service::Lock one;
		const Hold all(one);
#endif
		Lookups::Kept kept{.badge = 0, .generation = generation};
		const Session made = s.session(c, number, server, who, kept.badge);
		if (made == Session::Later) {
			{
				const Hold hold(s.lock);
				s.lookups.later(number, who.team);
			}
			pause(100 * kMs);
			continue;
		}
		std::vector<uint64_t> tokens;
		kaos_handle_t old = 0;
		{
			const Hold hold(s.lock);
			tokens = made == Session::Made ? s.lookups.made(number, who.team, kept, old)
			                               : s.lookups.refused(number, who.team);
			if (made == Session::Made && !s.teams.contains(who.team)) { // it is gone meanwhile
				std::vector<uint64_t> none;
				(void)s.lookups.forget(who.team, none);
				old = kept.badge;
			}
		}
		s.answer(c, tokens, made == Session::Made ? KAOS_LOOKUP_DONE : KAOS_LOOKUP_NOT_ALLOWED,
		         number, kept);
		close(old);
	}
}

void Server::run()
{
	turns_.resize(services().size());
	for (size_t i = 0; i < services().size(); i++) {
		start_thread(work, i, kWorkerPriority, "sessions");
	}
	start_thread(receive, 0, kLookupPriority, "lookup");
}

} // namespace kaos::registrar
